/*
 * jobs.c
 *
 * msf_jobs_run (frontend.h): one job per file, on every core, the results handed back in the
 * files' order.
 *
 * The lexer and the parser are pure per file (text in; tokens and a tree out; the tables read
 * only), so the files of a pass run in parallel with nothing shared. What a job finds is taken
 * on the calling thread, in index order: the output and every hash are those of a run one file
 * after another.
 *
 * The workers stay a window of jobs ahead of the take at most, so that the results held at
 * once stay few. The long jobs (`first`) start before the others, and outside the window: none
 * of them is the last job running while the other workers wait.
 *
 * With one worker, or fewer than two jobs, no thread is started: each job is done and taken in
 * turn on the calling thread.
 */

#include <unistd.h>

#include "internal.h"


/* How far the workers may run ahead of the take: this many jobs per worker. */
static const size_t WINDOW_PER_WORKER = 16;

/*
 * A worker's stack, as large as the main thread's: the parser and the pattern matcher recurse,
 * and a worker's default stack is 512 KB on macOS.
 */
static const size_t WORKER_STACK_BYTES = (size_t)8 << 20;


/* The jobs of one run, shared by the workers and the take under `lock`. */
typedef struct {
    size_t count;
    MsfJobWork work;
    void *context;

    void **results;            /* per job: what its work returned */
    bool *done;                /* per job: its result is in `results` */

    size_t *first_order;       /* deduplicated valid long jobs, started before the others */
    size_t first_count;
    size_t first_started;
    bool *is_first;            /* per job */

    size_t next;               /* the next of the other jobs a worker starts */
    size_t taken;              /* how many jobs the take has had */
    size_t window;

    pthread_mutex_t lock;
    pthread_cond_t finished;   /* a job is done: the take may go on */
    pthread_cond_t moved;      /* the take went on: a worker may start a job further ahead */
} Pool;


unsigned msf_jobs_workers(unsigned jobs) {
    if (jobs != 0) {
        return jobs;
    }

    long cores = sysconf(_SC_NPROCESSORS_ONLN);

    return cores >= 1 ? (unsigned)cores : 1;
}


/* ============================================================
 * THE WORKERS
 * ============================================================ */

/* Past the long jobs among the others: they were started first. */
static void skip_long_jobs(Pool *pool) {
    while (pool->next < pool->count && pool->is_first[pool->next]) {
        pool->next++;
    }
}


/*
 * The next job a worker starts, with the lock held: a long one first; else the next of the
 * others, once it is within the window (the worker waits for the take to move). `count` when
 * none is left.
 */
static size_t next_job(Pool *pool) {
    if (pool->first_started < pool->first_count) {
        size_t job = pool->first_order[pool->first_started];
        pool->first_started++;
        return job;
    }

    skip_long_jobs(pool);

    while (pool->next < pool->count && pool->next >= pool->taken + pool->window) {
        pthread_cond_wait(&pool->moved, &pool->lock);
    }

    skip_long_jobs(pool);

    if (pool->next == pool->count) {
        return pool->count;
    }

    size_t job = pool->next;
    pool->next++;
    return job;
}


static void *worker(void *argument) {
    Pool *pool = argument;

    for (;;) {
        pthread_mutex_lock(&pool->lock);
        size_t job = next_job(pool);
        pthread_mutex_unlock(&pool->lock);

        if (job == pool->count) {
            return NULL;
        }

        void *result = pool->work(pool->context, job);

        pthread_mutex_lock(&pool->lock);
        pool->results[job] = result;
        pool->done[job] = true;
        pthread_cond_signal(&pool->finished);
        pthread_mutex_unlock(&pool->lock);
    }
}


/* ============================================================
 * A RUN
 * ============================================================ */

static void destroy_lock(Pool *pool) {
    pthread_mutex_destroy(&pool->lock);
    pthread_cond_destroy(&pool->finished);
    pthread_cond_destroy(&pool->moved);
}


/*
 * The pool's lock made and its workers started, as many of `workers` as will start: how many.
 * When none starts, nothing has run, and the lock is gone again.
 */
static unsigned start_workers(Pool *pool, pthread_t *threads, unsigned workers) {
    if (pthread_mutex_init(&pool->lock, NULL) != 0) {
        return 0;
    }

    if (pthread_cond_init(&pool->finished, NULL) != 0) {
        pthread_mutex_destroy(&pool->lock);
        return 0;
    }

    if (pthread_cond_init(&pool->moved, NULL) != 0) {
        pthread_cond_destroy(&pool->finished);
        pthread_mutex_destroy(&pool->lock);
        return 0;
    }

    pthread_attr_t attributes;

    if (pthread_attr_init(&attributes) != 0) {
        destroy_lock(pool);
        return 0;
    }

    if (pthread_attr_setstacksize(&attributes, WORKER_STACK_BYTES) != 0) {
        pthread_attr_destroy(&attributes);
        destroy_lock(pool);
        return 0;
    }

    unsigned started = 0;

    while (started < workers &&
           pthread_create(&threads[started], &attributes, worker, pool) == 0) {
        started++;
    }

    pthread_attr_destroy(&attributes);

    if (started == 0) {
        destroy_lock(pool);
    }

    return started;
}


/* Each job's result taken in index order, as soon as it is done. The workers started, however
   many, do every job. */
static void take_in_order(Pool *pool, MsfJobTake take, void *context) {
    for (size_t index = 0; index < pool->count; index++) {
        pthread_mutex_lock(&pool->lock);

        while (!pool->done[index]) {
            pthread_cond_wait(&pool->finished, &pool->lock);
        }

        void *result = pool->results[index];
        pthread_mutex_unlock(&pool->lock);

        take(context, index, result);

        pthread_mutex_lock(&pool->lock);
        pool->taken = index + 1;
        pthread_cond_broadcast(&pool->moved);
        pthread_mutex_unlock(&pool->lock);
    }
}


static void free_pool(Pool *pool, pthread_t *threads) {
    free(threads);
    free(pool->results);
    free(pool->done);
    free(pool->is_first);
    free(pool->first_order);
}


MsfStatus jobs_run_status(unsigned jobs, size_t count, const size_t *first, size_t first_count,
                          MsfJobWork work, MsfJobTake take, void *context) {
    unsigned workers = msf_jobs_workers(jobs);

    if (workers == 1 || count < 2) {
        for (size_t index = 0; index < count; index++) {
            take(context, index, work(context, index));
        }

        return MSF_OK;
    }

    if ((size_t)workers > count) {
        workers = (unsigned)count;
    }

    Pool pool = {
        .count = count,
        .work = work,
        .context = context,
        .results = calloc(count, sizeof(void *)),
        .done = calloc(count, sizeof(bool)),
        .first_order = first_count != 0 ? calloc(first_count, sizeof(size_t)) : NULL,
        .is_first = calloc(count, sizeof(bool)),
        .window = WINDOW_PER_WORKER * (size_t)workers,
    };
    pthread_t *threads = calloc(workers, sizeof *threads);

    bool allocated = pool.results != NULL && pool.done != NULL && pool.is_first != NULL &&
                     threads != NULL && (first_count == 0 || pool.first_order != NULL);

    if (!allocated) {
        free_pool(&pool, threads);
        return MSF_ERROR_MEMORY;
    }

    for (size_t index = 0; first != NULL && index < first_count; index++) {
        size_t job = first[index];
        if (job < count && !pool.is_first[job]) {
            pool.is_first[job] = true;
            pool.first_order[pool.first_count++] = job;
        }
    }

    unsigned started = start_workers(&pool, threads, workers);

    if (started == 0) {
        free_pool(&pool, threads);
        return MSF_ERROR_THREAD;
    }

    take_in_order(&pool, take, context);

    for (unsigned index = 0; index < started; index++) {
        pthread_join(threads[index], NULL);
    }

    destroy_lock(&pool);
    free_pool(&pool, threads);
    return MSF_OK;
}


bool msf_jobs_run(unsigned jobs, size_t count, const size_t *first, size_t first_count,
                  MsfJobWork work, MsfJobTake take, void *context) {
    return jobs_run_status(jobs, count, first, first_count, work, take, context) == MSF_OK;
}
