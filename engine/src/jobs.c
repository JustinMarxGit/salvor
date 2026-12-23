/*
 * salvor-engine — long jobs, each in a worker process of its own (docs/protocol.md,
 * "Jobs"). A worker is this program started again (`salvor-engine job <kind>`): a crash
 * in the TestDisk core ends that job, never the engine, and the engine keeps answering
 * the app while jobs run. One thread per job passes the worker's events on.
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "child.h"
#include "jobs.h"

typedef struct job job_t;
struct job
{
  int n;
  proto_t *p;
  child_t *child;
  salvor_thread_t *reader;
  int reported;  /* the worker sent its own job_finished: it takes no more stop, skip or jump */
  int done;      /* the worker has exited and its events are all out */
  job_t *next;
};

static job_t *jobs = NULL;
static salvor_mutex_t *lock = NULL;
static int last_n = 0;

/* Passes the worker's events on, marked with the job's number. Its job_finished waits
   until the worker has exited, so a finished job no longer holds the drive or its files
   open (Windows won't delete an open file, or lock a volume with a handle open). */
static void pass_events_on(void *arg)
{
  job_t *job = arg;
  char *line;
  int code;
  cJSON *finished = NULL;
  while((line = child_read_line(job->child)) != NULL)
  {
    cJSON *msg = cJSON_Parse(line);
    const cJSON *event = cJSON_GetObjectItemCaseSensitive(msg, "event");
    free(line);
    if(!cJSON_IsObject(msg) || !cJSON_IsString(event))
    {
      cJSON_Delete(msg);
      continue;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(msg, "job");
    cJSON_AddNumberToObject(msg, "job", job->n);
    if(strcmp(event->valuestring, "job_finished") == 0)
    {
      mutex_lock(lock);
      job->reported = 1;
      mutex_unlock(lock);
      if(finished == NULL)
        finished = msg;
      else
        cJSON_Delete(msg);
    }
    else
      proto_send(job->p, msg);
  }
  code = child_wait(job->child);
  if(finished != NULL)
    proto_send(job->p, finished);
  else
  {
    cJSON *msg = cJSON_CreateObject();
    char text[200];
    if(code < 0)
      snprintf(text, sizeof(text), "The job ended unexpectedly: the system stopped its process.");
    else
      snprintf(text, sizeof(text), "The job ended unexpectedly (its process exited with code %d).", code);
    cJSON_AddStringToObject(msg, "event", "job_finished");
    cJSON_AddNumberToObject(msg, "job", job->n);
    cJSON_AddStringToObject(msg, "result", "failed");
    cJSON_AddStringToObject(msg, "message", text);
    proto_send(job->p, msg);
  }
  mutex_lock(lock);
  job->done = 1;
  mutex_unlock(lock);
}

static void free_job(job_t *job)
{
  thread_join(job->reader);
  child_free(job->child);
  free(job);
}

/* Frees the jobs that have finished. */
static void tidy(void)
{
  job_t **link = &jobs;
  while(*link != NULL)
  {
    job_t *job = *link;
    int done;
    mutex_lock(lock);
    done = job->done;
    mutex_unlock(lock);
    if(done)
    {
      *link = job->next;
      free_job(job);
    }
    else
      link = &job->next;
  }
}

/* ---- requests answered by a worker ---------------------------------------------------- */

typedef struct call call_t;
struct call
{
  proto_t *p;
  cJSON *id;
  child_t *child;
  salvor_thread_t *reader;
  char crashed[300];
  int done;
  call_t *next;
};

static call_t *calls = NULL;

/* Passes the worker's events on, and its reply once it has exited: as with a job, the
   answer means the worker no longer holds the drive or its files open. */
static void answer_call(void *arg)
{
  call_t *call = arg;
  char *line;
  cJSON *reply = NULL;
  while((line = child_read_line(call->child)) != NULL)
  {
    cJSON *msg = cJSON_Parse(line);
    const cJSON *event = cJSON_GetObjectItemCaseSensitive(msg, "event");
    free(line);
    if(!cJSON_IsObject(msg) || !cJSON_IsString(event))
    {
      cJSON_Delete(msg);
      continue;
    }
    if(strcmp(event->valuestring, "reply") == 0)
    {
      if(reply == NULL)
        reply = msg;
      else
        cJSON_Delete(msg);
    }
    else
      proto_send(call->p, msg);
  }
  child_wait(call->child);
  if(reply != NULL)
  {
    const cJSON *error = cJSON_GetObjectItemCaseSensitive(reply, "error");
    if(cJSON_IsObject(error))
    {
      const cJSON *code = cJSON_GetObjectItemCaseSensitive(error, "code");
      const cJSON *message = cJSON_GetObjectItemCaseSensitive(error, "message");
      proto_error(call->p, call->id, cJSON_IsString(code) ? code->valuestring : "failed",
          cJSON_IsString(message) ? message->valuestring : "");
    }
    else
      proto_reply(call->p, call->id, cJSON_DetachItemFromObjectCaseSensitive(reply, "result"));
    cJSON_Delete(reply);
  }
  else
    proto_error(call->p, call->id, "worker_failed", call->crashed);
  mutex_lock(lock);
  call->done = 1;
  mutex_unlock(lock);
}

static void free_call(call_t *call)
{
  thread_join(call->reader);
  child_free(call->child);
  cJSON_Delete(call->id);
  free(call);
}

static void tidy_calls(void)
{
  call_t **link = &calls;
  while(*link != NULL)
  {
    call_t *call = *link;
    int done;
    mutex_lock(lock);
    done = call->done;
    mutex_unlock(lock);
    if(done)
    {
      *link = call->next;
      free_call(call);
    }
    else
      link = &call->next;
  }
}

void jobs_call(proto_t *p, const cJSON *id, const char *kind, const cJSON *params, const char *crashed)
{
  const char *args[] = { "job", kind, NULL };
  call_t *call;
  char *text;
  if(lock == NULL)
    lock = mutex_new();
  tidy_calls();
  call = calloc(1, sizeof(*call));
  text = cJSON_PrintUnformatted(params);
  if(call == NULL || text == NULL)
  {
    free(call);
    cJSON_free(text);
    proto_error(p, id, "worker_failed", "Out of memory.");
    return;
  }
  call->child = child_start(args);
  if(call->child == NULL)
  {
    free(call);
    cJSON_free(text);
    proto_error(p, id, "worker_failed", "Salvor couldn't start the process that reads it.");
    return;
  }
  if(child_write(call->child, text, strlen(text)) == 0)
    child_write(call->child, "\n", 1);
  cJSON_free(text);
  call->p = p;
  call->id = cJSON_Duplicate(id, 1);
  snprintf(call->crashed, sizeof(call->crashed), "%s", crashed);
  call->reader = thread_start(answer_call, call);
  if(call->reader == NULL)
  {
    child_free(call->child);
    cJSON_Delete(call->id);
    free(call);
    proto_error(p, id, "worker_failed", "Salvor couldn't follow the process that reads it.");
    return;
  }
  call->next = calls;
  calls = call;
}

void jobs_start(proto_t *p, const cJSON *id, const char *kind, const cJSON *params)
{
  const char *args[] = { "job", kind, NULL };
  char *text;
  job_t *job;
  cJSON *result;
  if(lock == NULL)
    lock = mutex_new();
  tidy();
  job = calloc(1, sizeof(*job));
  text = cJSON_PrintUnformatted(params);
  if(job == NULL || text == NULL)
  {
    free(job);
    cJSON_free(text);
    proto_error(p, id, "job_failed", "Out of memory.");
    return;
  }
  job->child = child_start(args);
  if(job->child == NULL)
  {
    free(job);
    cJSON_free(text);
    proto_error(p, id, "job_failed", "Salvor couldn't start the job's process.");
    return;
  }
  /* If this fails the worker reads the end of its input, and says so. */
  if(child_write(job->child, text, strlen(text)) == 0)
    child_write(job->child, "\n", 1);
  cJSON_free(text);
  job->p = p;
  job->n = ++last_n;
  /* The reply goes out before any of the job's events: they wait in the pipe until
     the thread that passes them on starts. */
  result = cJSON_CreateObject();
  cJSON_AddNumberToObject(result, "job", job->n);
  proto_reply(p, id, result);
  job->reader = thread_start(pass_events_on, job);
  if(job->reader == NULL)
  {
    /* Nothing would read its events: tell it to stop, and say the job failed. */
    cJSON *msg = cJSON_CreateObject();
    child_write(job->child, "stop\n", 5);
    child_free(job->child);
    cJSON_AddStringToObject(msg, "event", "job_finished");
    cJSON_AddNumberToObject(msg, "job", job->n);
    cJSON_AddStringToObject(msg, "result", "failed");
    cJSON_AddStringToObject(msg, "message", "Salvor couldn't follow the job.");
    proto_send(p, msg);
    free(job);
    return;
  }
  job->next = jobs;
  jobs = job;
}

int jobs_stop(int n)
{
  return jobs_send(n, "stop");
}

int jobs_send(int n, const char *what)
{
  job_t *job;
  int found = -1;
  if(lock == NULL)
    return -1;
  for(job = jobs; job != NULL; job = job->next)
  {
    int done;
    if(job->n != n)
      continue;
    mutex_lock(lock);
    done = job->done || job->reported;
    mutex_unlock(lock);
    if(!done)
    {
      child_write(job->child, what, strlen(what));
      child_write(job->child, "\n", 1);
      found = 0;
    }
  }
  return found;
}

int jobs_running(void)
{
  job_t *job;
  int running = 0;
  if(lock == NULL)
    return 0;
  mutex_lock(lock);
  for(job = jobs; job != NULL; job = job->next)
    running |= !job->done;
  mutex_unlock(lock);
  return running;
}

void jobs_shutdown(void)
{
  job_t *job;
  for(job = jobs; job != NULL; job = job->next)
    child_write(job->child, "stop\n", 5);
  while(jobs != NULL)
  {
    job = jobs;
    jobs = job->next;
    free_job(job);
  }
  /* Requests still being answered end on their own, soon. */
  while(calls != NULL)
  {
    call_t *call = calls;
    calls = call->next;
    free_call(call);
  }
}
