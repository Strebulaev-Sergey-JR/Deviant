/* Tests disk_cache_file.c on the disk of the machine that builds it, with Mesa's own headers. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "util/disk_cache.h"

#define check(what) do { if (!(what)) { printf("line %d: not so: %s\n", __LINE__, #what); exit(1); } } while (0)

static char file[256];

static struct disk_cache *start(const char *driver)
{
   struct disk_cache *cache = disk_cache_create("zink", driver, 0);
   check(cache);
   return cache;
}

static off_t size_of_file(void)
{
   struct stat s;
   check(!stat(file, &s));
   return s.st_size;
}

/* Something that is told by its number. */
static size_t made(int number, uint8_t *data)
{
   const size_t size = 1 + (size_t)number * 7919 % 9000;
   for (size_t i = 0; i < size; i++)
      data[i] = number + i * 31;
   return size;
}

static void put_number(struct disk_cache *cache, int number)
{
   uint8_t data[9000];
   const size_t size = made(number, data);
   cache_key key;
   disk_cache_compute_key(cache, &number, sizeof(number), key);
   disk_cache_put(cache, key, data, size, NULL);
}

static bool has_number(struct disk_cache *cache, int number)
{
   uint8_t data[9000];
   const size_t size = made(number, data);
   size_t got = 0;
   cache_key key;
   disk_cache_compute_key(cache, &number, sizeof(number), key);
   void *there = disk_cache_get(cache, key, &got);
   const bool same = there && got == size && !memcmp(there, data, size);
   check(!there || same);
   free(there);
   return same;
}

static void *many(void *argument)
{
   for (int i = 0; i < 2000; i++) {
      put_number(argument, 10000 + rand() % 3000);
      has_number(argument, 10000 + rand() % 3000);
   }
   return NULL;
}

int main(void)
{
   char folder[] = "/tmp/cache-XXXXXX";
   check(mkdtemp(folder));
   snprintf(file, sizeof(file), "%s/zink-%zu.cache", folder, sizeof(void *) * 8);

   unsetenv("MESA_SHADER_CACHE_DIR");
   check(!disk_cache_create("zink", "one", 0));
   setenv("MESA_SHADER_CACHE_DIR", "/nowhere/at/all", 1);
   check(!disk_cache_create("zink", "one", 0));
   setenv("MESA_SHADER_CACHE_DIR", folder, 1);

   struct disk_cache *cache = start("one");
   for (int i = 0; i < 3000; i++) {
      check(!has_number(cache, i));
      put_number(cache, i);
      check(has_number(cache, i));
   }
   cache_key name;
   disk_cache_compute_key(cache, "name", 4, name);
   check(!disk_cache_has_key(cache, name));
   disk_cache_put_key(cache, name);
   check(disk_cache_has_key(cache, name) && !disk_cache_get(cache, name, NULL));
   printf("it keeps what it is given\n");

   /* Another program of the same game may read but not write. */
   struct disk_cache *other = start("one");
   check(has_number(other, 5));
   put_number(other, 5000);
   check(!has_number(other, 5000));
   disk_cache_destroy(other);
   disk_cache_destroy(cache);
   cache = start("one");
   for (int i = 0; i < 3000; i++)
      check(has_number(cache, i));
   check(disk_cache_has_key(cache, name));
   printf("and has it at the next start, %ld KB\n", (long)size_of_file() / 1024);

   const off_t before = size_of_file();
   for (int i = 0; i < 3000; i++)
      put_number(cache, i);
   check(size_of_file() == before);
   printf("the same is not written twice\n");

   put_number(cache, 7000);
   disk_cache_destroy(cache);
   check(!truncate(file, size_of_file() - 1));
   cache = start("one");
   check(!has_number(cache, 7000) && has_number(cache, 2999) && size_of_file() == before);
   put_number(cache, 7000);
   check(has_number(cache, 7000));
   printf("what was cut off is gone, and only that\n");

   cache_key key;
   int number = 7000;
   disk_cache_compute_key(cache, &number, sizeof(number), key);
   disk_cache_remove(cache, key);
   check(!has_number(cache, 7000));
   disk_cache_destroy(cache);
   FILE *broken = fopen(file, "r+b");
   check(broken && !fseek(broken, -1, SEEK_END));
   fputc(1, broken);
   fclose(broken);
   cache = start("one");
   check(!has_number(cache, 7000));
   put_number(cache, 7000);
   check(has_number(cache, 7000));
   printf("a broken one is not taken\n");

   for (int round = 0; round < 40; round++) {
      static uint8_t data[1 << 18];
      memset(data, round, sizeof(data));
      disk_cache_put(cache, key, data, sizeof(data), NULL);
   }
   const off_t large = size_of_file();
   disk_cache_destroy(cache);
   cache = start("one");
   printf("%ld KB with everything that was there before, %ld KB without\n", (long)large / 1024, (long)size_of_file() / 1024);
   check(size_of_file() < before + (1 << 18) + 4096);
   for (int i = 0; i < 3000; i++)
      check(has_number(cache, i));
   size_t size;
   uint8_t *last = disk_cache_get(cache, key, &size);
   check(last && size == 1 << 18 && last[0] == 39 && last[size - 1] == 39);
   free(last);

   pthread_t threads[4];
   for (int i = 0; i < 4; i++)
      pthread_create(&threads[i], NULL, many, cache);
   for (int i = 0; i < 4; i++)
      pthread_join(threads[i], NULL);
   disk_cache_destroy(cache);
   cache = start("one");
   check(has_number(cache, 2999));
   disk_cache_destroy(cache);
   printf("four threads at once do it no harm\n");

   cache = start("two");
   check(!has_number(cache, 1) && size_of_file() < 100);
   disk_cache_destroy(cache);
   printf("another driver begins anew\n");

   unlink(file);
   check(!rmdir(folder));
   return 0;
}
