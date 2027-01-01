#define _POSIX_C_SOURCE 200809L
#include "helpers.h"
#include "internal.h"
#include <stdlib.h>
#include <string.h>

/* Every runtime starts from its boot file, which holds the expander, core and
 * the compiler and needs heap of its own, so tests ask for the heap they use
 * beyond it. */
#define BOOT_HEAP ((size_t)512 * 1024)

ot_state* new_runtime(size_t heap_bytes, size_t stack_limit) {
  ot_state* rt = ot_create(heap_bytes + BOOT_HEAP, stack_limit);
  CHECK(rt);
  return rt;
}

ot_state* new_core_runtime(void) {
  ot_state* rt = new_runtime(1024 * 1024, 128 * 1024);
  if (!ot_load_core(rt, TEST_LIBRARY_DIR))
    test_fail(__FILE__, __LINE__, "cannot load core: %s", ot_error(rt));
  return rt;
}

ot_value eval(ot_state* rt, const char* source) {
  ot_value result;
  if (!ot_eval(rt, source, strlen(source), &result))
    test_fail(__FILE__, __LINE__, "%s\n  error: %s", source, ot_error(rt));
  return result;
}

void fill_heap(ot_state* rt, unsigned spare) {
  eval(rt, "(def hog nil) (def (hog-free n) (if (= n 0) nil (begin (set! hog (car hog)) "
           "(hog-free (- n 1))))) (def (hog-release) (set! hog nil))");
  ot_gc_stress(rt, false);
  const char* fill = "(while #t (set! hog (cons hog nil)))";
  ot_value result, count = ot_int((intptr_t)spare);
  if (ot_eval(rt, fill, strlen(fill), &result) || !strstr(ot_error(rt), "heap exhausted"))
    test_fail(__FILE__, __LINE__, "filling the heap: %s", ot_error(rt));
  if (!ot_call(rt, "hog-free", &count, 1, &result))
    test_fail(__FILE__, __LINE__, "freeing part of the heap: %s", ot_error(rt));
}

void release_heap(ot_state* rt) {
  ot_value result;
  if (!ot_call(rt, "hog-release", NULL, 0, &result))
    test_fail(__FILE__, __LINE__, "releasing the heap: %s", ot_error(rt));
}

void eval_file(ot_state* rt, const char* path) {
  size_t length;
  char* source = read_file(path, &length);
  ot_value result;
  if (!ot_eval(rt, source, length, &result))
    test_fail(__FILE__, __LINE__, "%s: %s", path, ot_error(rt));
  free(source);
}

void check_true(ot_state* rt, const char* source) {
  ot_value result = eval(rt, source);
  if (result != OT_TRUE)
    test_fail(__FILE__, __LINE__, "%s\n  expected #t, got %s", source, printed(rt, result));
}

void check_int(ot_state* rt, const char* source, intptr_t expected) {
  ot_value result = eval(rt, source);
  if (!oti_is_integer(result) || oti_integer_value(result) != expected)
    test_fail(__FILE__, __LINE__, "%s\n  expected %ld, got %s", source, (long)expected,
              printed(rt, result));
}

void check_printed(ot_state* rt, const char* source, const char* expected) {
  char* text = printed(rt, eval(rt, source));
  if (strcmp(text, expected))
    test_fail(__FILE__, __LINE__, "%s\n  expected %s, got %s", source, expected, text);
  free(text);
}

void check_error(ot_state* rt, const char* source, const char* message) {
  ot_value result;
  if (ot_eval(rt, source, strlen(source), &result))
    test_fail(__FILE__, __LINE__, "%s\n  expected error containing \"%s\", got %s", source, message,
              printed(rt, result));
  if (!strstr(ot_error(rt), message))
    test_fail(__FILE__, __LINE__, "%s\n  expected error containing \"%s\", got \"%s\"", source,
              message, ot_error(rt));
  check_int(rt, "(+ 20 22)", 42);
}

char* printed(ot_state* rt, ot_value value) {
  char* text = NULL;
  size_t size = 0;
  FILE* out = open_memstream(&text, &size);
  CHECK(out);
  ot_print(rt, out, value);
  CHECK(!fclose(out));
  return text;
}

char* read_file(const char* path, size_t* length) {
  FILE* file = fopen(path, "rb");
  if (!file) test_fail(__FILE__, __LINE__, "cannot open %s", path);
  size_t capacity = 4096, used = 0;
  char* data = malloc(capacity + 1);
  CHECK(data);
  for (;;) {
    used += fread(data + used, 1, capacity - used, file);
    CHECK(!ferror(file));
    if (feof(file)) break;
    capacity *= 2;
    data = realloc(data, capacity + 1);
    CHECK(data);
  }
  fclose(file);
  data[used] = 0;
  *length = used;
  return data;
}
