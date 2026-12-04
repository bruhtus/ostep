/*
 * This hash table implementation didn't have resize capabilities, and using
 * number as a key.
 *
 * References:
 * - OSTEP chapter 29
 * - https://www.interviewcake.com/concept/python/hash-map
 */
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>

#include "../libs-local/utils.h"

#define BUCKETS 101

struct node_st {
	unsigned key;
	struct node_st *next;
};

struct list_st {
	struct node_st *head;
	pthread_mutex_t mutex;
};

struct hash_table_st {
	struct list_st list[BUCKETS];
};

struct thread_insert_args_st {
	struct list_st *list;
	pthread_mutex_t *mutex;
	unsigned key;
};

static void *thread_insert_main(void *);
static int hash_insert(struct list_st *, unsigned);

int main(void)
{
	struct hash_table_st table;
	unsigned i, total_data;
	int retval;

	total_data = 16;
	pthread_t thread_ids[total_data];
	struct thread_insert_args_st thread_args[total_data];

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
		pthread_mutex_init(&table.list[i % BUCKETS].mutex, NULL);
	}

	for (i = 0; i < total_data; ++i) {
		/*
		 * To check the collision, which should happen at bucket 0.
		 */
		if (i == (total_data - 1))
			thread_args[i].key = BUCKETS;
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

	for (i = 0; i < BUCKETS; ++i) {
		struct node_st *cursor, *placeholder_cursor;

		retval = pthread_mutex_destroy(&table.list[i].mutex);
		if (retval) {
			print_err(retval, __LINE__, "pthread_mutex_destroy()");

			/*
			 * On linux, the failure condition for pthread_mutex_destroy()
			 * is only when the mutex is currently locked, so let's try
			 * unlock the mutext first and destroy the mutex.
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
		return NULL;
	}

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

	return 0;
}
