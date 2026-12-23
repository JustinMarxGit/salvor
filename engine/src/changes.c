/*
 * salvor-engine — lists of changes to a drive, and the base64 they travel in
 * (changes.h).
 *
 * Copyright (C) 2026 Justin Marx
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "changes.h"

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

char *base64_encode(const unsigned char *data, size_t size)
{
  const size_t len = (size + 2) / 3 * 4;
  char *text = malloc(len + 1);
  char *o = text;
  size_t i;
  if(text == NULL)
    return NULL;
  for(i = 0; i + 3 <= size; i += 3)
  {
    const unsigned v = (unsigned)data[i] << 16 | (unsigned)data[i + 1] << 8 | data[i + 2];
    *o++ = b64[v >> 18 & 63];
    *o++ = b64[v >> 12 & 63];
    *o++ = b64[v >> 6 & 63];
    *o++ = b64[v & 63];
  }
  if(i < size)
  {
    const unsigned v = (unsigned)data[i] << 16 | (i + 1 < size ? (unsigned)data[i + 1] << 8 : 0);
    *o++ = b64[v >> 18 & 63];
    *o++ = b64[v >> 12 & 63];
    *o++ = i + 1 < size ? b64[v >> 6 & 63] : '=';
    *o++ = '=';
  }
  *o = '\0';
  return text;
}

static int b64_value(const char c)
{
  if(c >= 'A' && c <= 'Z')
    return c - 'A';
  if(c >= 'a' && c <= 'z')
    return c - 'a' + 26;
  if(c >= '0' && c <= '9')
    return c - '0' + 52;
  if(c == '+')
    return 62;
  if(c == '/')
    return 63;
  return -1;
}

unsigned char *base64_decode(const char *text, size_t *size)
{
  const size_t len = strlen(text);
  size_t pad = 0;
  size_t i;
  unsigned char *data;
  unsigned char *o;
  if(len % 4 != 0)
    return NULL;
  if(len > 0 && text[len - 1] == '=')
    pad = len > 1 && text[len - 2] == '=' ? 2 : 1;
  data = malloc(len / 4 * 3 + 1);
  if(data == NULL)
    return NULL;
  o = data;
  for(i = 0; i < len; i += 4)
  {
    const int last = i + 4 == len;
    const int a = b64_value(text[i]);
    const int b = b64_value(text[i + 1]);
    const int c = last && pad == 2 ? 0 : b64_value(text[i + 2]);
    const int d = last && pad >= 1 ? 0 : b64_value(text[i + 3]);
    unsigned v;
    if(a < 0 || b < 0 || c < 0 || d < 0)
    {
      free(data);
      return NULL;
    }
    v = (unsigned)a << 18 | (unsigned)b << 12 | (unsigned)c << 6 | (unsigned)d;
    *o++ = (unsigned char)(v >> 16);
    if(!(last && pad == 2))
      *o++ = (unsigned char)(v >> 8);
    if(!(last && pad >= 1))
      *o++ = (unsigned char)v;
  }
  *size = (size_t)(o - data);
  return data;
}

void changes_free(changes_t *c)
{
  size_t i;
  for(i = 0; i < c->n; i++)
  {
    free(c->items[i].old);
    free(c->items[i].now);
  }
  free(c->items);
  memset(c, 0, sizeof(*c));
}

uint64_t changes_bytes(const changes_t *c)
{
  uint64_t total = 0;
  size_t i;
  for(i = 0; i < c->n; i++)
    total += c->items[i].size;
  return total;
}

static int by_offset(const void *a, const void *b)
{
  const change_t *x = a;
  const change_t *y = b;
  return x->offset < y->offset ? -1 : x->offset > y->offset;
}

int changes_from_json(const cJSON *list, changes_t *out, char *error, size_t size)
{
  const cJSON *item;
  uint64_t total = 0;
  size_t i;
  memset(out, 0, sizeof(*out));
  if(!cJSON_IsArray(list))
  {
    snprintf(error, size, "changes must be a list.");
    return -1;
  }
  out->cap = (size_t)cJSON_GetArraySize(list);
  out->items = calloc(out->cap > 0 ? out->cap : 1, sizeof(change_t));
  if(out->items == NULL)
  {
    snprintf(error, size, "Out of memory.");
    return -1;
  }
  cJSON_ArrayForEach(item, list)
  {
    const cJSON *offset = cJSON_GetObjectItemCaseSensitive(item, "offset");
    const cJSON *old = cJSON_GetObjectItemCaseSensitive(item, "old");
    const cJSON *now = cJSON_GetObjectItemCaseSensitive(item, "new");
    change_t *c = &out->items[out->n];
    size_t old_size = 0;
    size_t new_size = 0;
    if(!cJSON_IsNumber(offset) || offset->valuedouble < 0 || offset->valuedouble >= 9007199254740992.0 ||
        offset->valuedouble != (double)(uint64_t)offset->valuedouble ||
        !cJSON_IsString(old) || !cJSON_IsString(now))
    {
      snprintf(error, size, "Each change needs an offset and its old and new bytes.");
      changes_free(out);
      return -1;
    }
    c->offset = (uint64_t)offset->valuedouble;
    c->old = base64_decode(old->valuestring, &old_size);
    c->now = base64_decode(now->valuestring, &new_size);
    out->n++;
    if(c->old == NULL || c->now == NULL)
    {
      snprintf(error, size, "A change's bytes aren't base64.");
      changes_free(out);
      return -1;
    }
    if(old_size != new_size || new_size == 0)
    {
      snprintf(error, size, "A change's old and new bytes must be the same length, and not empty.");
      changes_free(out);
      return -1;
    }
    c->size = new_size;
    total += new_size;
    if(total > CHANGES_MAX_BYTES)
    {
      snprintf(error, size, "These changes are larger than Salvor can write at once (%u MiB).",
          CHANGES_MAX_BYTES >> 20);
      changes_free(out);
      return -1;
    }
  }
  qsort(out->items, out->n, sizeof(change_t), by_offset);
  for(i = 1; i < out->n; i++)
    if(out->items[i - 1].offset + out->items[i - 1].size > out->items[i].offset)
    {
      snprintf(error, size, "Two changes overlap (at byte %llu).", (unsigned long long)out->items[i].offset);
      changes_free(out);
      return -1;
    }
  return 0;
}

cJSON *changes_to_json(const changes_t *c, const int swapped)
{
  cJSON *list = cJSON_CreateArray();
  size_t i;
  if(list == NULL)
    return NULL;
  for(i = 0; i < c->n; i++)
  {
    const change_t *ch = &c->items[i];
    cJSON *item = cJSON_CreateObject();
    char *old = base64_encode(swapped ? ch->now : ch->old, ch->size);
    char *now = base64_encode(swapped ? ch->old : ch->now, ch->size);
    if(item == NULL || old == NULL || now == NULL ||
        cJSON_AddNumberToObject(item, "offset", (double)ch->offset) == NULL ||
        cJSON_AddStringToObject(item, "old", old) == NULL ||
        cJSON_AddStringToObject(item, "new", now) == NULL)
    {
      free(old);
      free(now);
      cJSON_Delete(item);
      cJSON_Delete(list);
      return NULL;
    }
    free(old);
    free(now);
    cJSON_AddItemToArray(list, item);
  }
  return list;
}
