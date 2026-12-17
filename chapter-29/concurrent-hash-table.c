#define _GNU_SOURCE

/*
 * This hash table implementation didn't have resize capabilities, and using
 * number as a key.
 *
 * References:
 * - OSTEP chapter 29
 * - https://www.interviewcake.com/concept/python/hash-map
 */
#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <unistd.h>

#include "../libs-local/utils.h"

#define BUCKETS 101

struct node_st {
	unsigned key;
	struct node_st *next;
};

struct list_st {
	struct node_st *head;
	pthread_mutex_t mutex;
	unsigned length;
};

struct hash_table_st {
	struct list_st list[BUCKETS];
};

struct thread_insert_args_st {
	struct list_st *list;
	pthread_mutex_t *mutex;
	unsigned key;
};

struct thread_lookup_args_st {
	struct node_st *node;
	pthread_t *thread_id_key;
	pthread_mutex_t *mutex;
	unsigned lookup_key;
};

static void *thread_insert_main(void *);
static void *thread_lookup_main(void *);

static int hash_insert(struct list_st *, unsigned);

int main(void)
{
	struct node_st *cursor, *placeholder_cursor;
	struct hash_table_st table;
	pthread_attr_t pthread_attr;
	pthread_t thread_id_key;
	cpu_set_t cpu_set;
	unsigned i, list_len, total_data, lookup_key, lookup_bucket;
	int retval;

	total_data = 34;
	pthread_t thread_ids[total_data];
	struct thread_insert_args_st thread_args[total_data];

	lookup_key = 101;
	lookup_bucket = lookup_key % BUCKETS;

	long num_cpus = sysconf(_SC_NPROCESSORS_ONLN);
	if (num_cpus == -1) {
		perror("sysconf() failed");
		return 42;
	}

	retval = pthread_attr_init(&pthread_attr);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_attr_init()"
		);
		return 69;
	}

	/*
	 * Each bucket use a list to prevent "collision", which is when
	 * different key is inserted into the same bucket as another key.
	 *
	 * For example (assuming total buckets are 101):
	 * Bucket 0:
	 * - Key 0
	 * - Key 101
	 * Bucket 1:
	 * - Key 1
	 * - Key 102
	 * Bucket 2:
	 * - Key 2
	 * ...
	 *
	 * The problem with this mechanism is that, as the list in the bucket
	 * grow, the time needed to lookup the specific key will increase because
	 * we are iterating the list one by one.
	 */
	for (i = 0; i < BUCKETS; ++i) {
		table.list[i].head = NULL;
		table.list[i].length = 0;
		pthread_mutex_init(&table.list[i % BUCKETS].mutex, NULL);
	}

	for (i = 0; i < total_data; ++i) {
		/*
		 * To check the collision, which should happen at bucket 0.
		 * Be careful of unsigned wrapping.
		 */
		if (i < 18)
			thread_args[i].key = BUCKETS * i;
		else
			thread_args[i].key = i;

		thread_args[i].list = table.list;
		thread_args[i].mutex = &thread_args[i].list->mutex;

		retval = pthread_create(
			thread_ids + i,
			NULL,
			thread_insert_main,
			thread_args + i
		);
		if (retval) {
			total_data = i;
			/*
			 * Add extra info in stderr before flushing the message
			 * in print_err().
			 */
			dprintf(2, "Iteration %u ", i);
			print_err(retval, __LINE__, "pthread_create()");
			break;
		}
	}

	for (i = 0; i < total_data; ++i) {
		retval = pthread_join(thread_ids[i], NULL);
		if (retval) {
			dprintf(2, "Iteration %u ", i);
			print_err(retval, __LINE__, "pthread_join()");

			/*
			 * There might be some problem if we immediately
			 * break before waiting for all sub-threads to finish.
			 * For example, potential memory leak from the
			 * sub-threads' stack.
			 */
			continue;
		}
	}

	thread_id_key = 0;
	list_len = table.list[lookup_bucket].length;
	struct thread_lookup_args_st thread_lookup_args[list_len];
	for (i = 0, cursor = table.list[lookup_bucket].head; i < list_len; ++i) {
		thread_lookup_args[i].node = cursor;
		thread_lookup_args[i].thread_id_key = &thread_id_key;
		thread_lookup_args[i].lookup_key = lookup_key;
		thread_lookup_args[i].mutex = &table.list[lookup_bucket].mutex;

		/*
		 * Use modulo to make sure that the assignment of CPU cores is within
		 * the number of CPU cores available in the system.
		 */
		CPU_ZERO(&cpu_set);
		CPU_SET(i % num_cpus, &cpu_set);

		retval = pthread_attr_setaffinity_np(
			&pthread_attr,
			sizeof(cpu_set),
			&cpu_set
		);
		if (retval) {
			list_len = i;
			dprintf(2, "Iteration %u ", i);
			print_err(
				retval,
				__LINE__,
				"pthread_attr_setaffinity_np()"
			);
			break;
		}

		/*
		 * Reusing the same pthread attribute object is fine because we are only
		 * using that as reference to create a thread, so there is no effect on
		 * the created thread if we change the object value.
		 *
		 * Reference:
		 * https://stackoverflow.com/a/13437862
		 */
		retval = pthread_create(
			thread_ids + i,
			&pthread_attr,
			thread_lookup_main,
			thread_lookup_args + i
		);
		if (retval) {
			list_len = i;
			print_err(
				retval,
				__LINE__,
				"pthread_create()"
			);
			break;
		}

		cursor = cursor->next;
		if (!cursor)
			break;
	}

	for (i = 0; i < list_len; ++i) {
		retval = pthread_join(
			thread_ids[i],
			NULL
		);
		if (retval) {
			dprintf(2, "Iteration %u ", i);
			print_err(
				retval,
				__LINE__,
				"pthread_join()"
			);

			/*
			 * There might be some problem if we immediately
			 * break before waiting for all sub-threads to finish.
			 * For example, potential memory leak from the
			 * sub-threads' stack.
			 */
			continue;
		}
	}

	if (thread_id_key)
		printf("Key %u found in thread ID %lu\n", lookup_key, thread_id_key);
	else
		printf("Key %u not found\n", lookup_key);

	retval = pthread_attr_destroy(&pthread_attr);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_attr_destroy()"
		);
		return 69;
	}

	for (i = 0; i < BUCKETS; ++i) {
		retval = pthread_mutex_destroy(&table.list[i].mutex);
		if (retval) {
			print_err(retval, __LINE__, "pthread_mutex_destroy()");

			/*
			 * On linux, the failure condition for pthread_mutex_destroy()
			 * is only when the mutex is currently locked, so let's try
			 * unlock the mutex first and destroy the mutex.
			 *
			 * This is probably not an optimal solution, because we don't
			 * know why the mutex is locked when trying to destroy the mutex.
			 */
			retval = pthread_mutex_unlock(&table.list[i].mutex);
			if (retval) {
				print_err(retval, __LINE__, "pthread_mutex_unlock()");
				return 69;
			}

			pthread_mutex_destroy(&table.list[i].mutex);
		}

		for (cursor = table.list[i].head; cursor != NULL;) {
			placeholder_cursor = cursor;
			cursor = cursor->next;
			free(placeholder_cursor);
		}
	}

	return 0;
}

static void *thread_insert_main(void *params)
{
	unsigned bucket_num;
	int retval;

	struct thread_insert_args_st *args = params;

	retval = pthread_mutex_lock(args->mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_lock()"
		);
		return NULL;
	}

	bucket_num = args->key % BUCKETS;

	retval = hash_insert(args->list + bucket_num, args->key);
	if (retval == -1) {
		dprintf(
			2,
			"hash_insert() failed on bucket %u for key %u\n",
			bucket_num,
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

static void *thread_lookup_main(void *params)
{
	int retval;

	struct thread_lookup_args_st *args = params;

	int current_cpu = sched_getcpu();
	if (current_cpu == -1) {
		print_err(
			errno,
			__LINE__,
			"sched_getcpu()"
		);
		return NULL;
	}

	printf("CPU: %d, key: %u\n", current_cpu, args->node->key);

	if (args->node->key == args->lookup_key) {
		retval = pthread_mutex_lock(args->mutex);
		if (retval) {
			print_err(
				retval,
				__LINE__,
				"pthread_mutex_lock()"
			);
			return NULL;
		}

		*args->thread_id_key = pthread_self();
		printf("thread_id_key: %lu\n", *args->thread_id_key);

		retval = pthread_mutex_unlock(args->mutex);
		if (retval) {
			print_err(
				retval,
				__LINE__,
				"pthread_mutex_unlock()"
			);
			return NULL;
		}
	}

	return NULL;
}

static int hash_insert(struct list_st *list, unsigned key)
{
	struct node_st *new_node = malloc(sizeof(*new_node) * 1);
	if (!new_node) {
		perror("malloc() failed");
		return -1;
	}

	new_node->key = key;
	new_node->next = list->head;
	list->head = new_node;
	++(list->length);

	return 0;
}
