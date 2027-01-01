/* What the UI's libraries and otium.ffi get from an operating system on the
 * desktop: files, and finding functions by name. Files are the image's own, or
 * under /data. */
#include "files.h"
#include "symbols.h"

#include <ffi.h>
#include <hb.h>
#include <plutosvg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const embedded_file* find_embedded(const char* path) {
  for (size_t i = 0; i < embedded_file_count; i++)
    if (strcmp(embedded_files[i].path, path) == 0) return &embedded_files[i];
  return NULL;
}

static char* read_file(const char* path, size_t* length) {
  FILE* file = fopen(path, "rb");
  if (!file) return NULL;
  char* bytes = NULL;
  long size = fseek(file, 0, SEEK_END) ? -1 : ftell(file);
  if (size > 0 && !fseek(file, 0, SEEK_SET) && (bytes = malloc((size_t)size)) &&
      fread(bytes, 1, (size_t)size, file) != (size_t)size) {
    free(bytes);
    bytes = NULL;
  }
  fclose(file);
  *length = bytes ? (size_t)size : 0;
  return bytes;
}

/* HarfBuzz is built without its own. A built-in font is used where it lies in
 * flash. */
hb_blob_t* hb_blob_create_from_file_or_fail(const char* path) {
  const embedded_file* file = find_embedded(path);
  if (file)
    return hb_blob_create_or_fail((const char*)file->data, file->length, HB_MEMORY_MODE_READONLY,
                                  NULL, NULL);
  size_t length;
  char* bytes = read_file(path, &length);
  return bytes ? hb_blob_create_or_fail(bytes, length, HB_MEMORY_MODE_WRITABLE, bytes, free) : NULL;
}

/* Stands in for plutosvg_document_load_from_file in renderer.c. */
plutosvg_document_t* otos_load_svg(const char* path, float width, float height) {
  const embedded_file* file = find_embedded(path);
  if (file)
    return plutosvg_document_load_from_data((const char*)file->data, (int)file->length, width,
                                            height, NULL, NULL);
  size_t length;
  char* bytes = read_file(path, &length);
  return bytes ? plutosvg_document_load_from_data(bytes, (int)length, width, height, free, bytes)
               : NULL;
}

/* The runtime's stand-ins for dlopen and dlsym. */
bool ot_host_library(const char* name) {
  return strcmp(name, "otium-ui") == 0 || strcmp(name, "sdl") == 0 ||
         strcmp(name, "otium-net") == 0;
}

void* ot_host_symbol(const char* name) {
  size_t low = 0, high = host_symbol_count;
  while (low < high) {
    size_t middle = (low + high) / 2;
    int order = strcmp(name, host_symbols[middle].name);
    if (order == 0) return (void*)host_symbols[middle].function;
    if (order < 0) high = middle;
    else low = middle + 1;
  }
  return NULL;
}

/* C can't call back into Otium here: the code that does it is made at run
 * time, and memory that can hold it is scarce. */
void* ffi_closure_alloc(size_t size, void** code) {
  (void)size;
  *code = NULL;
  return NULL;
}

void ffi_closure_free(void* closure) { (void)closure; }
