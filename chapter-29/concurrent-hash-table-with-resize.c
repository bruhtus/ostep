/*
 * References:
 * - https://benhoyt.com/writings/hash-table-in-c/
 * - https://github.com/tsoding/ht.h/blob/main/ht.h
 */
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <limits.h>

#include "../libs-local/utils.h"

#define ARRAY_LEN(arr) (sizeof(arr) / sizeof(*arr))

/*
 * Using unsigned long in macro to make sure we know the type (?).
 */
#define FNV_OFFSET 14695981039346656037UL
#define FNV_PRIME 1099511628211UL

struct hash_table_entry_st {
	char *key;
	int value;
};

/*
 * capacity is the total items that the table can accommodate.
 * filled is the total items filling the table.
 */
struct hash_table_st {
	struct hash_table_entry_st *entries;
	unsigned capacity;
	unsigned filled;
};

struct thread_set_entry_args_st {
	struct hash_table_st *table;
	const char *key;
	pthread_mutex_t *mutex;
	int value;
};

static void *thread_set_entry(void *);

static unsigned long hash_key(const char *const);

static int ht_init(struct hash_table_st *, unsigned);

static int ht_get(
	struct hash_table_st *const,
	const char *const,
	const char **
);

static int ht_set(struct hash_table_st *const, const char *const, int);
static int ht_expand(struct hash_table_st *const);

static int ht_set_entry(
	struct hash_table_entry_st *,
	const char *const,
	unsigned *,
	unsigned,
	int
);

int main(void)
{
	const char *retkey;
	struct hash_table_st table;
	unsigned i, total_data;
	int retval;

	total_data = 16;
	pthread_t thread_ids[total_data];
	struct thread_set_entry_args_st thread_set_entry_args[total_data];
	char input_key[total_data][10]; // For example: bucket16.

	retval = ht_init(&table, total_data);
	if (retval == -1)
		return 42;

	pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

	for (i = 0; i < total_data; ++i) {
		retval = snprintf(
			input_key[i],
			ARRAY_LEN(input_key[i]),
			"bucket%d",
			i
		);
		if (retval < 0) {
			total_data = i;
			print_err(errno, __LINE__, "snprintf()");
			break;
		} else if (retval >= (int)ARRAY_LEN(input_key[i])) {
			total_data = i;
			dprintf(2, "input_key overflow!\n");
			break;
		}

		thread_set_entry_args[i].table = &table;
		thread_set_entry_args[i].key = input_key[i];
		thread_set_entry_args[i].mutex = &mutex;
		thread_set_entry_args[i].value = i;

		retval = pthread_create(
			thread_ids + i,
			NULL,
			thread_set_entry,
			thread_set_entry_args + i
		);
		if (retval) {
			total_data = i;
			print_err(retval, __LINE__, "pthread_create()");
			break;
		}
	}

	for (i = 0; i < total_data; ++i) {
		retval = pthread_join(thread_ids[i], NULL);
		if (retval) {
			print_err(
				retval,
				__LINE__,
				"pthread_join()"
			);
			goto cleanup;
		}
	}

	retval = ht_get(&table, "bucket8", &retkey);
	switch (retval) {
		case -1:
			dprintf(2, "Key %s not found\n", retkey);
			goto cleanup;
		default:
			printf("Value %d in key %s\n", retval, retkey);
			break;
	}

cleanup:
	/*
	 * Table capacity might exceed total data because of expansion.
	 */
	for (i = 0; i < table.capacity; ++i)
		free(table.entries[i].key);

	free(table.entries);

	if (retval == -1)
		return 69;

	return 0;
}

static void *thread_set_entry(void *params)
{
	int retval;

	struct thread_set_entry_args_st *args = params;

	retval = pthread_mutex_lock(args->mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_lock()"
		);
		return NULL;
	}

	retval = ht_set(args->table, args->key, args->value);
	if (retval == -1) {
		dprintf(
			2,
			"ht_set() failed to insert key %s",
			args->key
		);
		goto unlock;
	}

unlock:
	retval = pthread_mutex_unlock(args->mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_unlock()"
		);
		return NULL;
	}

	return NULL;
}

/*
 * Using FNV-1a hash according to the reference.
 * More info:
 * https://en.wikipedia.org/wiki/Fowler%E2%80%93Noll%E2%80%93Vo_hash_function#FNV-1a_hash
 */
static unsigned long hash_key(const char *const key)
{
	const char *p;

	unsigned long hash = FNV_OFFSET;

	for (p = key; *p != '\0'; ++p) {
		/*
		 * Using bitwise XOR operation.
		 */
		hash ^= (unsigned long)(*p);

		hash *= FNV_PRIME;
	}

	return hash;
}

static int ht_init(struct hash_table_st *table, unsigned capacity)
{
	/*
	 * malloc() and calloc() behavior with size 0 is implementation dependent,
	 * so let's treat that as an error to avoid some overhead.
	 */
	if (!capacity) {
		dprintf(2, "capacity can not be 0\n");
		return -1;
	}

	table->capacity = capacity;
	table->filled = 0;

	/*
	 * For the linear probing, which will look for empty entry on
	 * the next slot if the current slot is not empty. That is why
	 * we need to zero-out the entries (?).
	 *
	 * Is calloc() gonna throw an error if the unsigned value wrapped?
	 *
	 * References:
	 * - https://en.wikipedia.org/wiki/Open_addressing
	 * - https://stackoverflow.com/q/199333 (detect integer overflow)
	 */
	table->entries = calloc(capacity, sizeof(*table->entries));
	if (!table->entries) {
		print_err(errno, __LINE__, "calloc()");
		return -1;
	}

	return 0;
}

/*
 * Value -1 means key not found, anything else means that is the key.
 */
static int ht_get(
	struct hash_table_st *const table,
	const char *const key,
	const char **retkey
)
{
	const char *current_key;
	unsigned i, current_index;

	int value = -1;
	unsigned long hash = hash_key(key);

	/*
	 * Assumed that the caller is the one managing the lifetime of
	 * the key object.
	 *
	 * There is no guarantee that the key was saved in a variable,
	 * it could be a string literal. So using retkey here make sure
	 * that we got the same key that was provided, and we can use
	 * that in an error message.
	 */
	*retkey = key;

	/*
	 * Ensure the current_index within the capacity (?).
	 */
	current_index = hash & (table->capacity - 1);
	current_key = table->entries[current_index].key;

	/*
	 * Not sure if this is faster than linked list, especially if we assign
	 * each node on each dedicated thread, and then doing a lookup on those
	 * specific node only. Assigning each node with each dedicated thread make
	 * us able to run the lookup in parallel, to a certain degree, depending on
	 * the CPU cores we have. If the CPU cores are less than the total nodes
	 * available in the linked list, we will do the lookup in sequential order
	 * for some of the nodes.
	 */
	for (i = current_index; current_key != NULL;) {
		if (strcmp(key, current_key) == 0) {
			value = table->entries[i].value;
			break;
		}

		if (++i >= table->capacity)
			i = 0;

		if (i == current_index) {
			dprintf(2, "Run out of space (line: %d)\n", __LINE__);
			break;
		}

		current_key = table->entries[i].key;
	}

	return value;
}

/*
 * Return -1 means error.
 */
static int ht_set(
	struct hash_table_st *const table,
	const char *const key,
	int value
)
{
	int retval;

	/*
	 * Reserve negative number for error code.
	 */
	if (value < 0) {
		dprintf(2, "value %d is less than zero\n", value);
		retval = -1;
		goto exit;
	}

	if (table->filled >= (table->capacity / 2)) {
		retval = ht_expand(table);
		if (retval < 0) {
			dprintf(2, "ht_expand() failed (line %d)\n", __LINE__);
			goto exit;
		}
	}

	retval = ht_set_entry(
		table->entries,
		key,
		&table->filled,
		table->capacity,
		value
	);
	if (retval == -1) {
		dprintf(2, "ht_set_entry() failed (line %d)\n", __LINE__);
		goto exit;
	}

exit:
	return retval;
}

/*
 * Return -1 means normal error.
 * Return -2 means unsigned wrapping.
 */
static int ht_expand(struct hash_table_st *const table)
{
	unsigned i;
	int retval;

	/*
	 * Reference:
	 * https://cmu-sei.github.io/secure-coding-standards/sei-cert-c-coding-standard/rules/integers-int/int30-c/
	 */
	if (table->capacity > (UINT_MAX / 2)) {
		dprintf(
			2,
			"capacity %u exceed max value (line %d)\n",
			table->capacity,
			__LINE__
		);
		retval = -2;
		goto exit;
	}

	unsigned new_capacity = table->capacity * 2;

	/*
	 * I assumed we need to create new allocation instead of using realloc()
	 * because we need to recalculate new hash, as the capacity increase (?).
	 */
	struct hash_table_entry_st *new_entries = calloc(
		new_capacity,
		sizeof(*new_entries)
	);
	if (!new_entries) {
		print_err(errno, __LINE__, "calloc()");
		retval = -1;
		goto exit;
	}

	for (i = 0; i < table->capacity; ++i) {
		struct hash_table_entry_st entry = table->entries[i];
		if (entry.key != NULL) {
			retval = ht_set_entry(
				new_entries,
				entry.key,
				NULL,
				new_capacity,
				entry.value
			);
			if (retval == -1) {
				dprintf(2, "ht_set_entry() failed (line %d\n)", __LINE__);
				goto move_entry_failed;
			}

			free(entry.key);
		}
	}

	free(table->entries);

	table->entries = new_entries;
	table->capacity = new_capacity;

	return 0;

move_entry_failed:
	free(new_entries);
exit:
	return retval;
}

/*
 * Return -1 means error.
 * Return 0 means update existing value.
 * Return 1 means add new value.
 */
static int ht_set_entry(
	struct hash_table_entry_st *entries,
	const char *const key,
	unsigned *filled,
	unsigned capacity,
	int value
)
{
	char *current_key;
	unsigned i, current_index;

	int retval = -1;

	/*
	 * Reserve negative number for error code.
	 */
	if (value < 0) {
		dprintf(2, "value %d is less than zero\n", value);
		goto exit;
	}

	/*
	 * Ensure the current_index within the capacity (?).
	 */
	unsigned long hash = hash_key(key);
	current_index = hash & (capacity - 1);
	current_key = entries[current_index].key;

	for (i = current_index; current_key != NULL;) {
		if (strcmp(key, current_key) == 0) {
			entries[i].value = value;
			retval = 0;
			goto exit;
		}

		/*
		 * In case the slot after the current_index already filled, but the slot
		 * before the current_index is still empty. So, wrap to the beginning if
		 * we reach the end of table.
		 */
		if (++i >= capacity)
			i = 0;

		/*
		 * If the iterator after increment is the same as current_index, it means
		 * we are going back to the collision bucket, which is not empty.
		 */
		if (i == current_index) {
			dprintf(2, "Run out of space (line: %d)\n", __LINE__);
			goto exit;
		}

		/*
		 * Found the index with empty key.
		 */
		current_key = entries[i].key;
		if (!current_key) {
			current_index = i;
			break;
		}
	}

	size_t key_len = strlen(key) + 1;

	current_key = malloc(sizeof(*current_key) * key_len);
	if (!current_key)
		goto exit;

	/*
	 * We are using new memory allocation, so the memory allocation
	 * should not overlap with input key.
	 */
	memcpy(current_key, key, key_len);

	/*
	 * This is to prevent increasing filled count when we expand the hash table.
	 */
	if (filled != NULL)
		++(*filled);

	entries[current_index].key = current_key;
	entries[current_index].value = value;
	retval = 1;

exit:
	return retval;
}
