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
	struct hash_table_entry_st *entries;
	const char *key;
	unsigned *filled;
	pthread_mutex_t *mutex;
	unsigned capacity;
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
			print_err(errno, __LINE__, "snprintf()");
			goto cleanup;
		} else if (retval >= (int)ARRAY_LEN(input_key[i])) {
			dprintf(2, "input_key overflow!\n");
			goto cleanup;
		}

		thread_set_entry_args[i].entries = table.entries;
		thread_set_entry_args[i].key = input_key[i];
		thread_set_entry_args[i].filled = &table.filled;
		thread_set_entry_args[i].mutex = &mutex;
		thread_set_entry_args[i].capacity = table.capacity;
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
			return 69;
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

	retval = ht_set_entry(
		args->entries,
		args->key,
		args->filled,
		args->capacity,
		args->value
	);
	if (retval == -1) {
		dprintf(
			2,
			"ht_set_entry() failed to insert key %s",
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
		print_err(errno, __LINE__, "malloc()");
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

	if (!filled) {
		dprintf(2, "filled can not be NULL\n");
		goto exit;
	}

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

	++(*filled);

	entries[current_index].key = current_key;
	entries[current_index].value = value;
	retval = 1;

exit:
	return retval;
}
