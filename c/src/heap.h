#ifndef OTIUM_HEAP_H
#define OTIUM_HEAP_H

#include "otium.h"
#include <assert.h>

/* The integers that fit in a tagged word; integers.c has the rest.
 * OTIUM_SMALL_INTS keeps to those a 32-bit word holds, to test the others. */
#ifdef OTIUM_SMALL_INTS
#define OTI_IMMEDIATE_MIN (-((intptr_t)1 << 30))
#define OTI_IMMEDIATE_MAX (((intptr_t)1 << 30) - 1)
#else
#define OTI_IMMEDIATE_MIN (INTPTR_MIN / 2)
#define OTI_IMMEDIATE_MAX (INTPTR_MAX / 2)
#endif

/* Tagged words can be added and multiplied as they are when overflowing the
 * word is the same as not fitting in it. */
#if OTIUM_FAST_INT_REPR && !defined(OTIUM_SMALL_INTS)
#define OTI_WORD_ARITHMETIC 1
#else
#define OTI_WORD_ARITHMETIC 0
#endif

/* These operations require immediate operands. False means that the answer
 * isn't one. */
static inline bool value_int_add(ot_value a, ot_value b, ot_value* out) {
  intptr_t n;
#if OTI_WORD_ARITHMETIC
  if (__builtin_add_overflow(ot_int_bits(a), ot_int_bits(b) - 1, &n)) return false;
  *out = (ot_value)n;
#else
  if (__builtin_add_overflow(ot_to_int(a), ot_to_int(b), &n) || n < OTI_IMMEDIATE_MIN ||
      n > OTI_IMMEDIATE_MAX)
    return false;
  *out = ot_int(n);
#endif
  return true;
}

static inline bool value_int_sub(ot_value a, ot_value b, ot_value* out) {
  intptr_t n;
#if OTI_WORD_ARITHMETIC
  if (__builtin_sub_overflow(ot_int_bits(a), ot_int_bits(b) - 1, &n)) return false;
  *out = (ot_value)n;
#else
  if (__builtin_sub_overflow(ot_to_int(a), ot_to_int(b), &n) || n < OTI_IMMEDIATE_MIN ||
      n > OTI_IMMEDIATE_MAX)
    return false;
  *out = ot_int(n);
#endif
  return true;
}

static inline bool value_int_mul(ot_value a, ot_value b, ot_value* out) {
  intptr_t n;
#if OTI_WORD_ARITHMETIC
  if (__builtin_mul_overflow(ot_int_bits(a) - 1, ot_to_int(b), &n)) return false;
  *out = (ot_value)n | 1;
#else
  if (__builtin_mul_overflow(ot_to_int(a), ot_to_int(b), &n) || n < OTI_IMMEDIATE_MIN ||
      n > OTI_IMMEDIATE_MAX)
    return false;
  *out = ot_int(n);
#endif
  return true;
}

/* A pointer to a pair has this in its low three bits, and to anything else
 * zero, so telling a pair takes no load. */
#define OTI_PAIR_TAG 4

static inline bool value_is_ptr(ot_value v) { return v != 0 && (v & 3) == 0; }

static inline bool value_is_pair(ot_value v) { return (v & 7) == OTI_PAIR_TAG; }

typedef struct oti_roots oti_roots;

struct oti_roots {
  oti_roots* previous;
  ot_value* slots;
  size_t count;
};

/* Roots that don't fit the LIFO list, such as global cells and native stack
 * frames, are visited by a hook the runtime installs: it calls visit on every
 * slot holding a managed value. */
typedef void (*oti_root_visitor)(void* context, ot_value* slot);
typedef void (*oti_root_hook)(void* data, oti_root_visitor visit, void* context);
/* Called once per collection, after everything live has been found and before
 * any memory is reused. It may call oti_heap_survivor and nothing else. */
typedef void (*oti_weak_hook)(void* data);

/* Sizes come from a profile: large for 64-bit hosts, small for 32-bit and
 * embedded targets, unless the build picks one. Objects never cross a block;
 * lines are what marking and reuse track. Chunks are aligned to their size,
 * hold their own metadata, and are handed out a block at a time. Objects of
 * OTI_LARGE_MIN bytes or more are allocated one by one and never move. */
#if !defined(OTIUM_GC_SMALL) && !defined(OTIUM_GC_LARGE)
#if SIZE_MAX == UINT32_MAX
#define OTIUM_GC_SMALL
#else
#define OTIUM_GC_LARGE
#endif
#endif
#ifdef OTIUM_GC_SMALL
#define OTI_LINE_BITS 6
#define OTI_BLOCK_BITS 12
#define OTI_CHUNK_BITS 19
#define OTI_LARGE_MIN 2048
#else
#define OTI_LINE_BITS 7
#define OTI_BLOCK_BITS 15
#define OTI_CHUNK_BITS 22
#define OTI_LARGE_MIN 8192
#endif
#define OTI_LINE ((size_t)1 << OTI_LINE_BITS)
#define OTI_BLOCK ((size_t)1 << OTI_BLOCK_BITS)
#define OTI_CHUNK ((size_t)1 << OTI_CHUNK_BITS)
#define OTI_LINES_PER_BLOCK (OTI_BLOCK / OTI_LINE)
#define OTI_BLOCKS_PER_CHUNK (OTI_CHUNK / OTI_BLOCK)

typedef struct oti_chunk oti_chunk;
typedef struct oti_large oti_large;
typedef struct oti_mark_segment oti_mark_segment;

typedef struct {
  unsigned char** items;
  size_t count, capacity;
} oti_block_list;

typedef struct {
  /* The allocation cursor is start + used, and inline allocation may bump it
   * to end, which is start + ready. Native code keeps the cursor in a
   * register and compares with end. Lowering ready to used sends every
   * allocation to the slow path. start is the beginning of the current hole,
   * which runs to hole_end; it holds nil up to filled. */
  unsigned char* start;
  size_t used, ready;
  unsigned char* end;
  unsigned char *hole_end, *filled;
  /* The block holding the hole, and the line to look for the next hole from. */
  unsigned char* block;
  size_t line;
  /* Objects bigger than a line that don't fit the current hole go here, in a
   * block of their own, instead of making the cursor give up its hole. */
  unsigned char *overflow, *overflow_end;
  /* Collection copies objects out of sparse blocks into these, while
   * evacuating; defragment says the next full collection should. */
  unsigned char *evacuation, *evacuation_end;
  bool evacuating, defragment;
  oti_chunk* chunks;
  oti_large* large;
  oti_block_list free_blocks, recyclable;
  /* Blocks not on the free list, bytes in large objects, and lines marked by
   * the last collection. Capacity limits object bytes, not these. */
  size_t blocks_used, large_bytes, live_lines;
  /* Blocks in use when live_lines was counted. */
  size_t swept_blocks;
  size_t capacity, limit;
  /* The current mark: 1, 2 or 3. An object or line is marked when it holds
   * the current value. */
  uint32_t epoch;
  /* The mark stack: one segment kept from initialization, and more borrowed
   * from free blocks while marking, so collection doesn't need malloc. */
  oti_mark_segment* marks;
  /* Check every collection against a separate trace (OTIUM_GC_VERIFY). */
  bool verify;
  /* Time spent collecting, and the longest collection, in nanoseconds. */
  uint64_t pause_nanoseconds, longest_pause;
  /* Statistics. allocated_bytes counts finished holes, overflow and large
   * objects; the current hole's share is start + used - hole_start. */
  unsigned char* hole_start;
  size_t allocated_at_collection;
  size_t collections, copied_bytes, allocated_bytes, reclaimed_bytes, peak_used, live_bytes,
      marked_bytes;
  oti_roots* roots;
  oti_root_hook hook;
  oti_weak_hook weak;
  void* hook_data;
#ifdef OTIUM_CHECK_ROOTS
#define OTI_QUARANTINE 16
  oti_block_list quarantine[OTI_QUARANTINE];
  size_t quarantine_next;
#endif
} oti_heap;

/* Capacity and limit cover the whole heap: blocks in use and large objects. */
bool oti_heap_init(oti_heap* h, size_t capacity);
void oti_heap_destroy(oti_heap* h);
bool oti_heap_set_limit(oti_heap* h, size_t limit);
/* Bytes the heap holds: live after the last collection plus allocated since. */
size_t oti_heap_used(const oti_heap* h);

static inline void oti_roots_push(oti_heap* h, oti_roots* r, ot_value* slots, size_t count) {
  *r = (oti_roots){h->roots, slots, count};
  h->roots = r;
}

static inline void oti_roots_pop(oti_heap* h, oti_roots* r) {
  assert(h->roots == r);
  h->roots = r->previous;
}

static inline void oti_heap_set_ready(oti_heap* h, size_t ready) {
  h->ready = ready;
  h->end = h->start + ready;
}

void oti_heap_collect(oti_heap* h);
/* Inside the weak hook: where v lives now, or 0 if it died. */
ot_value oti_heap_survivor(oti_heap* h, ot_value v);
/* Keep an object where it is from now on. */
void oti_heap_pin(ot_value v);
/* Whether v is the address of memory the heap manages. For assertions. */
bool oti_heap_contains(const oti_heap* h, ot_value v);
/* Zero means exhaustion. Every live managed value must be rooted across this call.
 * Fields are traced; trailing bytes are opaque. Returned fields start as nil. */
ot_value oti_heap_alloc(oti_heap* h, uint32_t kind, uint32_t fields, size_t bytes);
#define OTI_FILL_CHUNK (32 * 1024)
void oti_heap_fill(oti_heap* h);

/* Inline field access for runtime object operations. */
/* Eight bytes on every word size, low bits first:
 *
 *   info    1 set, 2 mark, 1 pinned, 1 reclaim, 1 large, 1 frozen, 1 unused,
 *           8 kind, 10 size in 8-byte units, 6 unused
 *   fields  10 traced fields, 22 identity or text hash
 *
 * An object that has moved holds its new address instead, whose low bit is
 * clear. Large objects don't fit the size and field counts, so theirs are in
 * the oti_large ahead of them. Native code writes the header as one 64-bit
 * store (see allocate-inline in lower.ot). */
typedef struct {
  uint32_t info, fields;
} oti_object_header;

/* The mark is zero for an object allocated since the last collection. Reclaim
 * marks what oti_reclaim reached; the collection that follows clears it on
 * every object it keeps. */
#define OTI_HEADER 1u
#define OTI_MARK_SHIFT 1
#define OTI_MARK_MASK (3u << OTI_MARK_SHIFT)
#define OTI_PINNED 8u /* stays where it is; large objects never move anyway */
#define OTI_RECLAIM 16u
#define OTI_IS_LARGE 32u
#define OTI_FROZEN 64u
#define OTI_KIND_SHIFT 8
#define OTI_SIZE_SHIFT 16
#define OTI_COUNT_MASK 1023u
#define OTI_HASH_SHIFT 10
#define OTI_HASH_MASK 0x3fffffu

_Static_assert(OTI_LARGE_MIN / 8 <= OTI_COUNT_MASK + 1, "small sizes fit the header");
_Static_assert(OTI_LARGE_MIN / sizeof(ot_value) <= OTI_COUNT_MASK + 1,
               "small field counts fit the header");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "a forwarding address starts the header");

/* Large objects follow this link, malloc'd one at a time. */
struct oti_large {
  oti_large *previous, *next;
  size_t size, fields;
};

/* Closures keep their code, a word the collector skips, ahead of their
 * captured values. internal.h checks that K_CLOSURE has this number. */
#define OTI_CODE_PREFIX_KIND 3
/* Objects of this kind are pointed to with OTI_PAIR_TAG. */
#define OTI_PAIR_KIND 1

/* Where an object is: its pointer without the tag. */
static inline oti_object_header* object_header(ot_value object) {
  return (oti_object_header*)(object & ~(ot_value)7);
}

/* The pointer to an object of kind at p. */
static inline ot_value object_pointer(void* p, uint32_t kind) {
  return (ot_value)p | (kind == OTI_PAIR_KIND ? OTI_PAIR_TAG : 0);
}

/* The header of a new object smaller than OTI_LARGE_MIN. */
static inline oti_object_header object_new_header(uint32_t kind, uint32_t fields, size_t size) {
  return (oti_object_header){
      OTI_HEADER | (kind & 255) << OTI_KIND_SHIFT | (uint32_t)(size / 8) << OTI_SIZE_SHIFT, fields};
}

static inline uint32_t object_info(ot_value object) { return object_header(object)->info; }

static inline const oti_large* object_large(ot_value object) {
  return (const oti_large*)object_header(object) - 1;
}

/* The object's bytes, header included, and how many traced fields it has. */
static inline size_t object_size(ot_value object) {
  uint32_t info = object_info(object);
  if (__builtin_expect(info & OTI_IS_LARGE, 0)) return object_large(object)->size;
  return (size_t)(info >> OTI_SIZE_SHIFT & OTI_COUNT_MASK) * 8;
}

static inline uint32_t object_field_count(ot_value object) {
  if (__builtin_expect(object_info(object) & OTI_IS_LARGE, 0))
    return (uint32_t)object_large(object)->fields;
  return object_header(object)->fields & OTI_COUNT_MASK;
}

static inline uint32_t object_kind(ot_value object) {
  return object_info(object) >> OTI_KIND_SHIFT & 255;
}

static inline ot_value* object_fields(ot_value object) {
  oti_object_header* o = object_header(object);
  return (ot_value*)(o + 1) + (object_kind(object) == OTI_CODE_PREFIX_KIND);
}

static inline void* object_bytes(ot_value object) {
  return object_fields(object) + object_field_count(object);
}

static inline uint32_t object_hash_bits(ot_value object) {
  return object_header(object)->fields >> OTI_HASH_SHIFT;
}

/* Objects get an identity the first time it's asked for, taken from their
 * address then. It's kept in the header, so it survives being moved. */
static inline uint32_t object_identity(ot_value object) {
  uint32_t identity = object_hash_bits(object);
  if (!identity) {
    identity = (uint32_t)(object >> 3) & OTI_HASH_MASK;
    if (!identity) identity = 1;
    object_header(object)->fields |= identity << OTI_HASH_SHIFT;
  }
  return identity;
}

/* Immutable text has no use for an identity, so tables keep a hash of its
 * bytes in the same bits. Zero until one is stored. */
static inline uint32_t object_text_hash(ot_value object) { return object_hash_bits(object); }

static inline void object_set_text_hash(ot_value object, uint32_t hash) {
  object_header(object)->fields |= (hash & OTI_HASH_MASK) << OTI_HASH_SHIFT;
}

static inline bool object_frozen(ot_value object) {
  return (object_info(object) & OTI_FROZEN) != 0;
}

static inline void object_freeze(ot_value object) { object_header(object)->info |= OTI_FROZEN; }

#endif
