/*
 * Mesa's cache of shaders for Windows, which it does not have one for: without it each OpenGL game
 * translated all of its shaders anew at every start, and stuttered at each one it met.
 *
 * All is in one file for a game. New things are only ever added to its end, in one go, so whatever
 * happens to the phone or the game there is at most one broken thing, the last. Where each thing
 * lies is read once at the start and then known. What a program is done with several times, as the
 * pipelines made for it grow, is there as often: once that is a third of the file it is written anew.
 */
#include "util/detect_os.h"

#if defined(ENABLE_SHADER_CACHE) && (DETECT_OS_WINDOWS || defined(DISK_CACHE_TEST))

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if DETECT_OS_WINDOWS
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include "util/disk_cache.h"
#include "util/simple_mtx.h"

/* A file larger than this begins anew: no game has so many shaders, but one that makes up its own
 * could go on for ever. */
#ifndef CACHE_MOST
#define CACHE_MOST (256u << 20)
#endif
/* What is there several times does not matter below this. */
#ifndef CACHE_WASTE
#define CACHE_WASTE (4u << 20)
#endif

#define FILE_MARK 0x31434c47u  /* "GLC1" */
#define THING_MARK 0x5a3c9e71u

struct file_head {
   uint32_t mark, thing_head;
   uint8_t driver[CACHE_KEY_SIZE];
};

/* A name says that it was there, and no more. What is wrong is only called so here, not in the file. */
enum { KIND_DATA, KIND_NAME, KIND_WRONG };

struct thing_head {
   uint32_t mark, kind, size;
   uint32_t sum;                /* of the data */
   uint8_t key[CACHE_KEY_SIZE];
};

struct thing {
   uint8_t key[CACHE_KEY_SIZE];
   uint32_t kind, size, sum;
   uint32_t at;                 /* of the data, 0 where there is no thing */
};

#if DETECT_OS_WINDOWS
typedef HANDLE file_t;
#define NO_FILE INVALID_HANDLE_VALUE
#else
typedef int file_t;
#define NO_FILE (-1)
#endif

struct disk_cache {
   simple_mtx_t lock;
   file_t file;
   bool writes;                 /* another program of the game may have been first */
   uint8_t driver[CACHE_KEY_SIZE];
   char *path;
   uint32_t end;                /* where the next thing goes */
   uint32_t live;               /* bytes of the file that are of use */
   struct thing *things;        /* by their keys, with room between */
   uint32_t count, room;        /* room is a power of two */
};

#if DETECT_OS_WINDOWS

/* The app gives the name as Android has it. */
static void
windows_name(char *to, size_t size, const char *path)
{
   snprintf(to, size, "%s%s", path[0] == '/' ? "\\\\?\\unix" : "", path);
}

static file_t
open_file(const char *path, bool writes)
{
   char name[1024];
   windows_name(name, sizeof(name), path);
   return CreateFileA(name, writes ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ,
                      writes ? FILE_SHARE_READ : FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                      writes ? OPEN_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}

static void
close_file(file_t file)
{
   CloseHandle(file);
}

static bool
read_at(file_t file, uint32_t at, void *data, uint32_t size)
{
   OVERLAPPED where = { .Offset = at };
   DWORD done = 0;
   return ReadFile(file, data, size, &done, &where) && done == size;
}

static bool
write_at(file_t file, uint32_t at, const void *data, uint32_t size)
{
   OVERLAPPED where = { .Offset = at };
   DWORD done = 0;
   return WriteFile(file, data, size, &done, &where) && done == size;
}

static uint32_t
file_size(file_t file)
{
   LARGE_INTEGER size;
   return !GetFileSizeEx(file, &size) ? 0 : size.QuadPart > UINT32_MAX ? UINT32_MAX : size.QuadPart;
}

static bool
cut_file(file_t file, uint32_t size)
{
   LARGE_INTEGER to = { .QuadPart = size };
   return SetFilePointerEx(file, to, NULL, FILE_BEGIN) && SetEndOfFile(file);
}

#else

static file_t
open_file(const char *path, bool writes)
{
   int file = open(path, writes ? O_RDWR | O_CREAT | O_CLOEXEC : O_RDONLY | O_CLOEXEC, 0600);
   if (file >= 0 && writes && flock(file, LOCK_EX | LOCK_NB)) {
      close(file);
      return NO_FILE;
   }
   return file;
}

static void
close_file(file_t file)
{
   close(file);
}

static bool
read_at(file_t file, uint32_t at, void *data, uint32_t size)
{
   return pread(file, data, size, at) == (ssize_t)size;
}

static bool
write_at(file_t file, uint32_t at, const void *data, uint32_t size)
{
   return pwrite(file, data, size, at) == (ssize_t)size;
}

static uint32_t
file_size(file_t file)
{
   const off_t size = lseek(file, 0, SEEK_END);
   return size < 0 ? 0 : size > UINT32_MAX ? UINT32_MAX : size;
}

static bool
cut_file(file_t file, uint32_t size)
{
   return !ftruncate(file, size);
}

#endif

/* Finds what was not written whole, not what someone has made up. */
static uint32_t
sum_of(const void *data, uint32_t size)
{
   const uint8_t *bytes = data;
   uint64_t sum = size, word;

   for (; size >= 8; size -= 8, bytes += 8) {
      memcpy(&word, bytes, 8);
      sum = (sum ^ word) * 0x9e3779b97f4a7c15ull;
      sum ^= sum >> 32;
   }
   for (word = 0; size; size--)
      word = word << 8 | bytes[size - 1];
   sum = (sum ^ word) * 0x9e3779b97f4a7c15ull;
   return sum >> 32;
}

/* Where the thing with this key is, or where it would go. */
static struct thing *
find(const struct disk_cache *cache, const uint8_t *key)
{
   uint32_t i;

   memcpy(&i, key, sizeof(i));
   for (;; i++) {
      struct thing *thing = &cache->things[i & (cache->room - 1)];
      if (!thing->at || !memcmp(thing->key, key, CACHE_KEY_SIZE))
         return thing;
   }
}

static bool
make_room(struct disk_cache *cache)
{
   struct thing *old = cache->things;
   const uint32_t had = cache->room;

   if (had && cache->count < had / 4 * 3)
      return true;
   cache->room = had ? had * 2 : 1024;
   cache->things = calloc(cache->room, sizeof(*cache->things));
   if (!cache->things) {
      cache->things = old;
      cache->room = had;
      return false;
   }
   for (uint32_t i = 0; i < had; i++) {
      if (old[i].at)
         *find(cache, old[i].key) = old[i];
   }
   free(old);
   return true;
}

/* That it lies at this place of the file from now on. */
static bool
note(struct disk_cache *cache, const struct thing_head *head, uint32_t at)
{
   struct thing *thing;

   if (!make_room(cache))
      return false;
   thing = find(cache, head->key);
   if (thing->at)
      cache->live -= sizeof(*head) + thing->size;
   else
      cache->count++;
   memcpy(thing->key, head->key, CACHE_KEY_SIZE);
   thing->kind = head->kind;
   thing->size = head->size;
   thing->sum = head->sum;
   thing->at = at;
   cache->live += sizeof(*head) + head->size;
   return true;
}

static void
forget_all(struct disk_cache *cache)
{
   if (cache->things)
      memset(cache->things, 0, cache->room * sizeof(*cache->things));
   cache->count = 0;
   cache->live = 0;
   cache->end = sizeof(struct file_head);
}

/* An empty file, or one that belongs to another driver or to nobody. */
static bool
begin_anew(struct disk_cache *cache)
{
   struct file_head head = { FILE_MARK, sizeof(struct thing_head) };

   forget_all(cache);
   memcpy(head.driver, cache->driver, sizeof(head.driver));
   return cut_file(cache->file, 0) && write_at(cache->file, 0, &head, sizeof(head));
}

/* Learns where everything is, by going from one to the next. */
static bool
read_all(struct disk_cache *cache)
{
   const uint32_t size = file_size(cache->file);
   uint8_t *part = malloc(1 << 16);
   uint32_t part_at = 0, part_size = 0;
   struct file_head head;

   if (!part)
      return false;
   forget_all(cache);
   if (size < sizeof(head) || size > CACHE_MOST || !read_at(cache->file, 0, &head, sizeof(head)) ||
       head.mark != FILE_MARK || head.thing_head != sizeof(struct thing_head) ||
       memcmp(head.driver, cache->driver, sizeof(head.driver))) {
      free(part);
      return cache->writes && begin_anew(cache);
   }
   while (cache->end + sizeof(struct thing_head) <= size) {
      struct thing_head thing;

      /* Most are small, so one look at the file shows many. */
      if (cache->end < part_at || cache->end + sizeof(thing) > part_at + part_size) {
         part_at = cache->end;
         part_size = size - part_at < 1 << 16 ? size - part_at : 1 << 16;
         if (!read_at(cache->file, part_at, part, part_size))
            break;
      }
      memcpy(&thing, part + (cache->end - part_at), sizeof(thing));
      if (thing.mark != THING_MARK || thing.size > size - cache->end - sizeof(thing) ||
          !note(cache, &thing, cache->end + sizeof(thing)))
         break;
      cache->end += sizeof(thing) + thing.size;
   }
   free(part);
   /* What was not written whole goes. */
   return !cache->writes || cache->end == size || cut_file(cache->file, cache->end);
}

static bool
rename_file(const char *from, const char *to)
{
#if DETECT_OS_WINDOWS
   char a[1024], b[1024];
   windows_name(a, sizeof(a), from);
   windows_name(b, sizeof(b), to);
   return MoveFileExA(a, b, MOVEFILE_REPLACE_EXISTING);
#else
   return !rename(from, to);
#endif
}

/* A file with only what is of use, in the place of this one. */
static void
write_anew(struct disk_cache *cache)
{
   struct disk_cache fresh = *cache;
   char path[1024];
   bool good;

   snprintf(path, sizeof(path), "%s.new", cache->path);
   fresh.things = NULL;
   fresh.room = 0;
   fresh.file = open_file(path, true);
   if (fresh.file == NO_FILE)
      return;
   good = begin_anew(&fresh);
   for (uint32_t i = 0; good && i < cache->room; i++) {
      const struct thing *thing = &cache->things[i];
      struct thing_head head = { THING_MARK, thing->kind, thing->size, thing->sum };
      uint8_t *data;

      if (!thing->at || thing->kind == KIND_WRONG)
         continue;
      memcpy(head.key, thing->key, CACHE_KEY_SIZE);
      if (!(data = malloc(sizeof(head) + thing->size)))
         good = false;
      else if (read_at(cache->file, thing->at, data + sizeof(head), thing->size) &&
               sum_of(data + sizeof(head), thing->size) == thing->sum) {
         memcpy(data, &head, sizeof(head));
         good = write_at(fresh.file, fresh.end, data, sizeof(head) + thing->size) &&
                note(&fresh, &head, fresh.end + sizeof(head));
         fresh.end += sizeof(head) + thing->size;
      }
      free(data);
   }
   /* Windows does not put a file in the place of one that is open, nor move one that is. */
   close_file(fresh.file);
   free(fresh.things);
   if (!good)
      return;
   close_file(cache->file);
   rename_file(path, cache->path);
   cache->file = open_file(cache->path, true);
   if (cache->file == NO_FILE || !read_all(cache)) {
      forget_all(cache);
      cache->writes = false;
   }
}

struct disk_cache *
disk_cache_create(const char *gpu_name, const char *driver_id, uint64_t driver_flags)
{
   const char *folder = getenv("MESA_SHADER_CACHE_DIR");
   const uint32_t pointer = sizeof(void *);
   struct disk_cache *cache;
   blake3_hasher ctx;
   char path[1024];

   if (!folder)
      return NULL;
   if (snprintf(path, sizeof(path), "%s/%s-%u.cache", folder, gpu_name, pointer * 8) >= (int)sizeof(path) - 16)
      return NULL;
   if (!(cache = calloc(1, sizeof(*cache))))
      return NULL;

   /* Both the driver below, which the caller names, and this library itself. */
   _mesa_blake3_init(&ctx);
   if (!disk_cache_get_function_identifier(disk_cache_create, &ctx))
      _mesa_blake3_update(&ctx, "?", 1);
   _mesa_blake3_update(&ctx, driver_id, strlen(driver_id) + 1);
   _mesa_blake3_update(&ctx, &driver_flags, sizeof(driver_flags));
   _mesa_blake3_update(&ctx, &pointer, sizeof(pointer));
   _mesa_blake3_final(&ctx, cache->driver);

   simple_mtx_init(&cache->lock, mtx_plain);
   cache->path = strdup(path);
   cache->writes = true;
   cache->file = cache->path ? open_file(path, true) : NO_FILE;
   if (cache->path && cache->file == NO_FILE) {
      cache->writes = false;
      cache->file = open_file(path, false);
   }
   if (cache->file == NO_FILE || !read_all(cache) || !make_room(cache)) {
      disk_cache_destroy(cache);
      return NULL;
   }
   if (cache->writes && cache->end - cache->live > CACHE_WASTE &&
       cache->end - cache->live > cache->live / 2)
      write_anew(cache);
   return cache;
}

struct disk_cache *
disk_cache_create_custom(const char *gpu_name, const char *driver_id, uint64_t driver_flags,
                         const char *cache_dir_name, uint32_t max_size)
{
   return disk_cache_create(cache_dir_name, driver_id, driver_flags);
}

void
disk_cache_destroy(struct disk_cache *cache)
{
   if (!cache)
      return;
   if (cache->file != NO_FILE)
      close_file(cache->file);
   simple_mtx_destroy(&cache->lock);
   free(cache->things);
   free(cache->path);
   free(cache);
}

/* All is in the file by the time that a call comes back. */
void
disk_cache_wait_for_idle(struct disk_cache *cache)
{
}

static void
put(struct disk_cache *cache, const uint8_t *key, uint32_t kind, const void *data, size_t size)
{
   struct thing_head head = { THING_MARK, kind, size, sum_of(data, size) };
   const struct thing *there;
   uint8_t *whole;

   if (!cache->writes || size > CACHE_MOST / 4 || !(whole = malloc(sizeof(head) + size)))
      return;
   memcpy(head.key, key, CACHE_KEY_SIZE);
   memcpy(whole, &head, sizeof(head));
   if (size)
      memcpy(whole + sizeof(head), data, size);

   simple_mtx_lock(&cache->lock);
   there = find(cache, key);
   if ((!there->at || there->kind != kind || there->size != size || there->sum != head.sum) &&
       cache->end + sizeof(head) + size <= CACHE_MOST) {
      if (write_at(cache->file, cache->end, whole, sizeof(head) + size) &&
          note(cache, &head, cache->end + sizeof(head)))
         cache->end += sizeof(head) + size;
      else
         /* The disk is full. The next start cuts off what is broken. */
         cache->writes = false;
   }
   simple_mtx_unlock(&cache->lock);
   free(whole);
}

void
disk_cache_put(struct disk_cache *cache, const cache_key key, const void *data, size_t size,
               struct cache_item_metadata *cache_item_metadata)
{
   put(cache, key, KIND_DATA, data, size);
}

void
disk_cache_put_nocopy(struct disk_cache *cache, const cache_key key, void *data, size_t size,
                      struct cache_item_metadata *cache_item_metadata)
{
   put(cache, key, KIND_DATA, data, size);
   free(data);
}

void
disk_cache_put_key(struct disk_cache *cache, const cache_key key)
{
   put(cache, key, KIND_NAME, NULL, 0);
}

bool
disk_cache_has_key(struct disk_cache *cache, const cache_key key)
{
   bool there;

   simple_mtx_lock(&cache->lock);
   const struct thing *thing = find(cache, key);
   there = thing->at && thing->kind == KIND_NAME;
   simple_mtx_unlock(&cache->lock);
   return there;
}

void *
disk_cache_get(struct disk_cache *cache, const cache_key key, size_t *size)
{
   struct thing thing;
   void *data;

   if (size)
      *size = 0;
   simple_mtx_lock(&cache->lock);
   thing = *find(cache, key);
   simple_mtx_unlock(&cache->lock);
   if (!thing.at || thing.kind != KIND_DATA || !(data = malloc(thing.size ? thing.size : 1)))
      return NULL;
   /* What is in the file stays where it is, so this needs no lock. */
   if (!read_at(cache->file, thing.at, data, thing.size) || sum_of(data, thing.size) != thing.sum) {
      free(data);
      disk_cache_remove(cache, key);
      return NULL;
   }
   if (size)
      *size = thing.size;
   return data;
}

/* Until the next start: whoever finds it wrong puts the right one there. */
void
disk_cache_remove(struct disk_cache *cache, const cache_key key)
{
   simple_mtx_lock(&cache->lock);
   struct thing *thing = find(cache, key);
   if (thing->at)
      thing->kind = KIND_WRONG;
   simple_mtx_unlock(&cache->lock);
}

void
disk_cache_compute_key(struct disk_cache *cache, const void *data, size_t size, cache_key key)
{
   blake3_hasher ctx;

   _mesa_blake3_init(&ctx);
   _mesa_blake3_update(&ctx, cache->driver, sizeof(cache->driver));
   _mesa_blake3_update(&ctx, data, size);
   _mesa_blake3_final(&ctx, key);
}

/* Android's own store for shaders is for apps, not for Windows programs. */
void
disk_cache_set_callbacks(struct disk_cache *cache, disk_cache_put_cb put_cb, disk_cache_get_cb get_cb)
{
}

#endif
