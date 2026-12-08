#include <errno.h>
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>

#include "../libs-local/utils.h"

struct node_st {
	long key;
	struct node_st *next;
	struct node_st *prev;
};

struct list_st {
	struct node_st *head;
	struct node_st *tail;
};

struct insert_args_st {
	pthread_mutex_t *mutex;
	struct list_st *list;
	struct node_st *node;
	pthread_cond_t *main_cond;
	long *counter;
	long key;
};

struct lookup_args_st {
	pthread_mutex_t *mutex;
	struct node_st *node;
	pthread_t *thread_id_key;
	pthread_cond_t *main_cond;
	long *counter;
	long lookup_key;
};

static void *insert_list(void *);
static void *lookup_list(void *);

static void append_node(
	struct list_st *,
	struct node_st *,
	long
);

int main(void)
{
	long i, num_cpus, counter, lookup_key;
	int retval;

	num_cpus = sysconf(_SC_NPROCESSORS_ONLN);
	if (num_cpus == -1) {
		print_err(
			errno,
			__LINE__,
			"sysconf()"
		);
		return 69;
	}

	pthread_cond_t main_cond = PTHREAD_COND_INITIALIZER;
	pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

	struct node_st alloc_pool[num_cpus];
	pthread_t thread_ids[num_cpus];
	struct insert_args_st thread_insert_args[num_cpus];
	struct lookup_args_st thread_lookup_args[num_cpus];

	struct list_st list = {
		.head = alloc_pool,
		.tail = alloc_pool,
	};

	/*
	 * Putting the mutex here so that the sub-thread
	 * did not finish first before the main thread
	 * going to sleep.
	 */
	retval = pthread_mutex_lock(&mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_lock()"
		);
		return 69;
	}

	for (i = 0, counter = 0; i < num_cpus; ++i) {
		thread_insert_args[i].mutex = &mutex;
		thread_insert_args[i].list = &list;
		thread_insert_args[i].node = alloc_pool + i;
		thread_insert_args[i].counter = &counter;
		thread_insert_args[i].main_cond = &main_cond;
		thread_insert_args[i].key = i;

		retval = pthread_create(
			thread_ids + i,
			NULL,
			insert_list,
			thread_insert_args + i
		);
		if (retval) {
			num_cpus = i;
			dprintf(2, "Iteration %ld ", i);
			print_err(
				retval,
				__LINE__,
				"pthread_create()"
			);
			break;
		}
	}

	/*
	 * Looks like there is no guarantee that the sleeping
	 * thread will immediately wake up after another
	 * thread sending the signal. Maybe it depends on
	 * which thread get the mutex (?).
	 *
	 * So if the sleeping thread did not get the mutex
	 * while there is already signal to wake it up, the
	 * sleeping thread will keep sleeping (?).
	 *
	 * Make sure counter and num_cpus has the same type
	 * to prevent incompatible comparison between
	 * different type.
	 */
	while (counter < num_cpus) {
		puts("main thread start sleeping (insert)");
		/*
		 * According to `man 3 pthread_cond_wait`,
		 * pthread_cond_wait() never return an error
		 * code (?).
		 */
		pthread_cond_wait(&main_cond, &mutex);
		puts("catch signal (insert)");
	}

	retval = pthread_mutex_unlock(&mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_unlock()"
		);
		return 69;
	}

	/*
	 * Assume the key is unique.
	 */
	lookup_key = 8;
	pthread_t thread_id_key = 0;
	for (i = 0, counter = 0; i < num_cpus; ++i) {
		thread_lookup_args[i].mutex = &mutex;
		thread_lookup_args[i].node = alloc_pool + i;
		thread_lookup_args[i].lookup_key = lookup_key;
		thread_lookup_args[i].thread_id_key = &thread_id_key;
		thread_lookup_args[i].main_cond = &main_cond;
		thread_lookup_args[i].counter = &counter;

		retval = pthread_create(
			thread_ids + i,
			NULL,
			lookup_list,
			thread_lookup_args + i
		);
		if (retval) {
			num_cpus = i;
			print_err(
				retval,
				__LINE__,
				"pthread_create()"
			);
			break;
		}
	}

	retval = pthread_mutex_lock(&mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_lock()"
		);
		return 69;
	}

	while (counter < num_cpus) {
		puts("main thread start sleeping (lookup)");
		pthread_cond_wait(&main_cond, &mutex);
		puts("catch signal (lookup)");
	}

	retval = pthread_mutex_unlock(&mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_unlock()"
		);
		return 69;
	}

	if (thread_id_key)
		printf(
			"Key %ld found in thread ID %lu\n",
			lookup_key,
			thread_id_key
		);
	else
		printf("Key %ld not found\n", lookup_key);

	return 0;
}

static void *insert_list(void *params)
{
	int retval;

	struct insert_args_st *args = params;

	retval = pthread_mutex_lock(args->mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_lock()"
		);
		return NULL;
	}

	++(*args->counter);
	append_node(args->list, args->node, args->key);

	/*
	 * According to `man 3 pthread_cond_signal`,
	 * pthread_cond_signal() never return an error
	 * code (?).
	 */
	pthread_cond_signal(args->main_cond);
	printf("fire off signal from key %ld\n", args->key);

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

static void *lookup_list(void *params)
{
	int retval;

	struct lookup_args_st *args = params;

	retval = pthread_mutex_lock(args->mutex);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_lock()"
		);
		return NULL;
	}

	++(*args->counter);

	if (args->node->key == args->lookup_key) {
		*args->thread_id_key = pthread_self();
		printf(
			"thread_id_key: %lu\n",
			*args->thread_id_key
		);
	}

	/*
	 * According to `man 3 pthread_cond_signal`,
	 * pthread_cond_signal() never return an error
	 * code (?).
	 */
	pthread_cond_signal(args->main_cond);
	printf(
		"fire off signal from thread ID %lu\n",
		pthread_self()
	);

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

static void append_node(
	struct list_st *list,
	struct node_st *node,
	long key
)
{
	struct node_st *current_tail_node = list->tail;
	node->key = key;

	node->next = NULL;

	current_tail_node->next = node;
	list->tail = node;

	if (node != list->head)
		node->prev = current_tail_node;
	else if (node == list->head)
		node->prev = NULL;
}
