#define _GNU_SOURCE

#include <errno.h>
#include <sched.h>
#include <stdio.h>
#include <pthread.h>
#include <unistd.h>

#include "../libs-local/utils.h"

struct node_st {
	unsigned key;
	struct node_st *next;
	struct node_st *prev;
};

struct list_st {
	struct node_st *head;
	struct node_st *tail;
};

struct append_args_st {
	pthread_mutex_t *lock;
	struct list_st *list;
	struct node_st *node;
	unsigned key;
};

static void *append_list(void *);

static void append_node(
	struct list_st *,
	struct node_st *,
	unsigned key
);

int main(void)
{
	long i, num_cpus;
	int retval;

	num_cpus = sysconf(_SC_NPROCESSORS_ONLN);
	if (num_cpus == -1) {
		perror("sysconf() failed");
		return 69;
	}

	pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

	/*
	 * node 1:
	 * - prev: NULL
	 * - next: NULL -> next: node 1
	 * node 2:
	 * - prev: node 1
	 * - next: NULL -> next: node 3
	 * node 3:
	 * - prev: node 2
	 * - next: NULL
	 *
	 * list:
	 * - head: node 1
	 * - tail: node 1
	 * list:
	 * - head: node 1
	 * - tail: node 2
	 * list:
	 * - head: node 1
	 * - tail: node 3
	 */
	struct node_st alloc_pool[num_cpus];
	pthread_t thread_ids[num_cpus];
	struct append_args_st thread_append[num_cpus];

	/*
	 * So that we can use this to indicate the end of
	 * list (going backward).
	 */
	alloc_pool[0].prev = NULL;

	struct list_st list = {
		.head = alloc_pool,
		.tail = alloc_pool,
	};

	for (i = 0; i < num_cpus; ++i) {
		thread_append[i].lock = &lock;
		thread_append[i].list = &list;
		thread_append[i].node = alloc_pool + i;
		thread_append[i].key = i;

		/*
		 * If thread 0 is not the first one running,
		 * is there any chance that will cause an
		 * error?
		 */
		retval = pthread_create(
			thread_ids + i,
			NULL,
			append_list,
			thread_append + i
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

	for (i = 0; i < num_cpus; ++i) {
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

	struct node_st *cursor = list.head;
	while (cursor) {
		printf("key: %u\n", cursor->key);
		cursor = cursor->next;
	}

	return 0;
}

static void *append_list(void *params)
{
	int retval;

	struct append_args_st *args = params;

	int current_cpu = sched_getcpu();
	if (current_cpu == -1) {
		print_err(
			errno,
			__LINE__,
			"sched_getcpu()"
		);
		return NULL;
	}

	retval = pthread_mutex_lock(args->lock);
	if (retval) {
		print_err(
			retval,
			__LINE__,
			"pthread_mutex_lock()"
		);
		return NULL;
	}

	printf(
		"CPU: %d, thread ID: %lu, key: %u\n",
		current_cpu,
		pthread_self(),
		args->key
	);

	append_node(args->list, args->node, args->key);

	retval = pthread_mutex_unlock(args->lock);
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
	unsigned key
)
{
	struct node_st *current_tail_node = list->tail;
	node->key = key;

	/*
	 * So that we can use this as indicator for the end
	 * of the list (going forward).
	 */
	node->next = NULL;

	current_tail_node->next = node;
	list->tail = node;

	if (node != list->head)
		node->prev = current_tail_node;
}
