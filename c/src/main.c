#define _POSIX_C_SOURCE 200809L
/* sigaltstack and SA_ONSTACK. */
#define _XOPEN_SOURCE 700
#include "otium.h"
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
/* Angle brackets keep the shared native code out of the amalgamation. */
#include <line/line-edit.h>
#ifndef OTIUM_LIBRARY_DIR
#define OTIUM_LIBRARY_DIR "lib"
#endif
#ifndef OTIUM_DEV_FILE
#define OTIUM_DEV_FILE "c/src/dev.ot"
#endif

/* launcher_options and launcher_help, from lib/catalog/options.json. */
#include "options.inc"

static volatile sig_atomic_t interrupt_requested;
/* The runtime the handlers interrupt, once it exists. */
static ot_state* volatile interrupt_runtime;

#ifndef __EMSCRIPTEN__
static void request(void) {
  if (interrupt_runtime) ot_request_interrupt(interrupt_runtime, 1);
  else interrupt_requested = 1;
}

static void interrupt_handler(int signal_number) {
  (void)signal_number;
  request();
}

/* Native code runs on small stacks with no room for a signal frame, so the
 * handlers here run on a stack of their own. */
static bool signal_stack(void) {
  static _Alignas(16) char memory[64 * 1024];
  static bool done;
  if (done) return true;
  stack_t stack = {.ss_sp = memory, .ss_size = sizeof(memory)};
  if (sigaltstack(&stack, NULL)) return false;
  done = true;
  return true;
}
#endif

#define SOURCE_LIMIT (16u * 1024u * 1024u)

typedef struct {
  const char *script, *source, *project, *dev_path;
  /* What --path and --load named, in order. */
  const char **paths, **loads;
  size_t path_count, load_count;
  size_t heap_init, heap_max, max_depth;
  unsigned watchdog;
  bool heap_max_given, repl, no_project, serve, server, gc_stats, gc_stats_json, vm, unlock_core;
  /* Where the program's arguments start. */
  int arguments;
} options;

__attribute__((format(printf, 1, 2))) static int usage_error(const char* format, ...) {
  va_list args;
  va_start(args, format);
  fputs("otium: ", stderr);
  vfprintf(stderr, format, args);
  fputc('\n', stderr);
  va_end(args);
  return 2;
}

/* Print the runtime's error, unless what stopped it was an interrupt or exit,
 * and return false. */
static bool failed(ot_state* rt, const char* where) {
  ot_report_error(rt, where, stderr);
  return false;
}

static bool load(ot_state* rt, const char* path) {
  return ot_eval_file(rt, path) || failed(rt, path);
}

static bool evaluate(ot_state* rt, const char* source, size_t length, const char* path) {
  ot_value result;
  ot_set_source_path(rt, path);
  if (!ot_eval(rt, source, length, &result)) return failed(rt, path);
  ot_print(rt, stdout, result);
  fputc('\n', stdout);
  fflush(stdout);
  return true;
}

/* Parse a positive decimal integer of at most limit. */
static bool integer_value(const char* text, unsigned long long limit, unsigned long long* out) {
  if (!*text) return false;
  for (const char* p = text; *p; p++)
    if (!isdigit((unsigned char)*p)) return false;
  errno = 0;
  unsigned long long value = strtoull(text, NULL, 10);
  if (errno || !value || value > limit) return false;
  *out = value;
  return true;
}

/* Fill o from argv. Returns 0 to continue, an exit status, or -1 to exit with
 * success. */
static int parse_options(int argc, char** argv, options* o) {
  *o = (options){.paths = malloc((size_t)argc * sizeof(char*)),
                 .loads = malloc((size_t)argc * sizeof(char*)),
                 .heap_init = 1024 * 1024,
                 .heap_max = 1024 * 1024 * 1024,
                 .watchdog = 2000,
                 .arguments = argc};
  if (!o->paths || !o->loads) return usage_error("out of host memory");
  for (int i = 1; i < argc; i++) {
    const char* token = argv[i];
    if (!strcmp(token, "--")) {
      if (!o->script && !o->source) {
        if (i + 1 == argc) return usage_error("-- requires a script");
        o->script = argv[++i];
      }
      o->arguments = i + 1;
      return 0;
    }
    if (!strcmp(token, "serve") && !o->script && !o->source && !o->serve) {
      o->serve = true;
      if (!o->dev_path) o->dev_path = "";
      continue;
    }
    if (!strcmp(token, "-e")) {
      if (i + 1 == argc) return usage_error("-e requires source");
      if (o->script || o->source)
        return usage_error("extra script; use --load or put application arguments after --");
      o->source = argv[++i];
      continue;
    }
    if (token[0] != '-' || !token[1]) {
      if (o->script || o->source)
        return usage_error("extra script; use --load or put application arguments after --");
      o->script = token;
      continue;
    }
    if (!strcmp(token, "-h")) token = "--help";
    else if (!strcmp(token, "-L")) token = "--path";
    const char* equals = strchr(token, '=');
    size_t spelling = equals ? (size_t)(equals - token) : strlen(token);
    const char *name = NULL, *kind = NULL;
    for (size_t k = 0; k < sizeof(launcher_options) / sizeof(*launcher_options); k++)
      if (spelling == strlen(launcher_options[k].name) + 2 && !strncmp(token, "--", 2) &&
          !strncmp(token + 2, launcher_options[k].name, spelling - 2)) {
        name = launcher_options[k].name;
        kind = launcher_options[k].kind;
      }
    if (!name) return usage_error("unknown option %s", argv[i]);
    const char* value = equals ? equals + 1 : NULL;
    unsigned long long number = 0;
    if (!strcmp(kind, "optional-path")) {
      if (!value) value = "";
    } else if (!strcmp(kind, "milliseconds")) {
      if (!value || (strcmp(value, "0") && !integer_value(value, 2147483647, &number)))
        return usage_error("--%s requires =MS (nonnegative integer)", name);
    } else if (!strcmp(kind, "flag")) {
      if (value) return usage_error("--%s takes no value", name);
    } else if (!strcmp(kind, "integer")) {
      if (!value) return usage_error("--%s requires =INTEGER", name);
      if (!integer_value(value, 18446744073709551615ull, &number))
        return usage_error("--%s requires an integer", name);
    } else if (!value) {
      if (i + 1 == argc) return usage_error("--%s requires a %s", name, kind);
      value = argv[++i];
    }
    if (!strcmp(name, "help")) {
      fputs(launcher_help, stdout);
      return -1;
    } else if (!strcmp(name, "repl")) o->repl = true;
    else if (!strcmp(name, "project")) o->project = value;
    else if (!strcmp(name, "no-project")) o->no_project = true;
    else if (!strcmp(name, "path")) o->paths[o->path_count++] = value;
    else if (!strcmp(name, "load")) o->loads[o->load_count++] = value;
    else if (!strcmp(name, "dev")) o->dev_path = value;
    else if (!strcmp(name, "dev-watchdog")) o->watchdog = (unsigned)number;
    else if (!strcmp(name, "c.server")) o->server = true;
    else if (!strcmp(name, "c.gc-stats")) o->gc_stats = true;
    else if (!strcmp(name, "c.gc-stats-json")) o->gc_stats_json = true;
    else if (!strcmp(name, "c.vm")) o->vm = true;
    else if (!strcmp(name, "c.unlock-core")) o->unlock_core = true;
    else if (!strcmp(name, "c.heap-init") || !strcmp(name, "c.heap-max")) {
      if (number > SIZE_MAX / 2 || (name[7] == 'i' && number < 1024))
        return usage_error("--%s out of range", name);
      if (name[7] == 'i') o->heap_init = (size_t)number;
      else {
        o->heap_max = (size_t)number;
        o->heap_max_given = true;
      }
    } else if (!strcmp(name, "c.max-depth")) {
      if (number > 4294967295ull) return usage_error("--c.max-depth out of range");
      o->max_depth = (size_t)number;
    }
  }
  return 0;
}

static int check_options(options* o) {
  if (o->project && o->no_project)
    return usage_error("--project and --no-project cannot be used together");
  if (o->server && (o->repl || o->serve || o->dev_path))
    return usage_error("--%s and --c.server cannot be used together", o->repl    ? "repl"
                                                                      : o->serve ? "serve"
                                                                                 : "dev");
  if (!o->heap_max_given && o->heap_max < o->heap_init) o->heap_max = o->heap_init;
  if (o->heap_max < o->heap_init) return usage_error("--c.heap-max must be at least --c.heap-init");
  if (!o->script && !o->source && !o->load_count && !o->serve && !o->server) o->repl = true;
  return 0;
}

/* Load paths: -L/--path first, then OTIUM_PATH, then the project's. */
static bool add_paths(ot_state* rt, const options* o) {
  for (size_t i = 0; i < o->path_count; i++)
    if (!ot_add_load_path(rt, o->paths[i])) return false;
  ot_value result, project = o->project      ? ot_make_string(rt, o->project, strlen(o->project))
                             : o->no_project ? OT_FALSE
                                             : OT_NIL;
  return project && ot_call(rt, "otium.core/%add-project-paths!", &project, 1, &result);
}

/* Load the server's Otium side: lib/otium/dev.ot, then the C runtime's part. */
static bool load_dev(ot_state* rt) {
  static const char require[] = "(require (otium.dev :as dev))";
  ot_value result;
  return ot_eval(rt, require, sizeof(require) - 1, &result) && ot_eval_file(rt, OTIUM_DEV_FILE) &&
         ot_eval(rt, "(ns user)", 9, &result);
}

static bool start_dev(ot_state* rt, const options* o) {
  ot_value result,
      args[] = {ot_make_string(rt, o->dev_path, strlen(o->dev_path)), ot_int(o->watchdog)};
  return args[0] && ot_call(rt, "otium.dev/%start!", args, 2, &result) &&
         ot_set_load_hook(rt, "otium.dev/record-load!");
}

static void stop_dev(ot_state* rt) {
  ot_value result, cancel = ot_bool(ot_interrupted(rt));
  ot_call(rt, "otium.dev/%stop!", &cancel, 1, &result);
  ot_set_load_hook(rt, NULL);
}

/* What the REPL has read and not yet evaluated. */
typedef struct {
  char* text;
  size_t length, capacity;
} input;

typedef enum { LINE_READ, LINE_END, LINE_FAILED, LINE_DISCARDED } line_status;

/* Add a line to in, from the line editor when editing, or else from the
 * standard input port, which the REPL shares with programs. */
static line_status read_line(ot_state* rt, input* in, bool editing) {
  const char* text;
  size_t length;
  if (editing) {
    text = ot_line_read(in->length ? "..> " : "> ");
    if (!text) return LINE_END;
    if (ot_line_interrupted()) return LINE_DISCARDED;
    length = strlen(text);
  } else {
    ot_value port, value;
    if (!ot_call(rt, "otium.core/%standard-input", NULL, 0, &port) ||
        !ot_call(rt, "otium.core/read-line", &port, 1, &value)) {
      if (!ot_interrupted(rt)) fprintf(stderr, "stdin: %s\n", ot_error(rt));
      return LINE_FAILED;
    }
    if (value == OT_EOF) return LINE_END;
    text = ot_string_data(value, &length);
  }
  if (length >= SOURCE_LIMIT - in->length) {
    fputs("<stdin>: source exceeds size limit\n", stderr);
    return LINE_FAILED;
  }
  if (in->capacity < in->length + length + 1) {
    size_t capacity = 2 * (in->length + length + 1);
    char* grown = realloc(in->text, capacity);
    if (!grown) {
      fputs("out of host memory\n", stderr);
      return LINE_FAILED;
    }
    in->text = grown;
    in->capacity = capacity;
  }
  memcpy(in->text + in->length, text, length);
  in->text[in->length + length] = '\n';
  in->length += length + 1;
  return LINE_READ;
}

/* Evaluate the whole forms in in, and keep the rest. False to stop. */
static bool run_input(ot_state* rt, input* in, bool editing) {
  size_t at = 0, end, error_offset;
  const char* error;
  ot_form_status status;
  while ((status = ot_scan_form(in->text, in->length, at, &end, &error, &error_offset)) ==
         OT_FORM_COMPLETE) {
    evaluate(rt, in->text + at, end - at, "<stdin>");
    int exit_status;
    if (ot_exit_status(rt, &exit_status) || (ot_interrupted(rt) && !editing)) return false;
    if (ot_interrupted(rt)) fputs("interrupted\n", stderr);
    at = end;
  }
  if (status == OT_FORM_ERROR) fprintf(stderr, "<stdin>:%zu: %s\n", error_offset, error);
  if (status != OT_FORM_INCOMPLETE) at = in->length;
  memmove(in->text, in->text + at, in->length - at);
  in->length -= at;
  fflush(stdout);
  return true;
}

/* The line editor is used on a terminal. Otherwise lines come from the
 * standard input port, as they do with the development server: reading a port
 * lets its threads run. */
static bool repl(ot_state* rt, bool dev, bool native) {
  bool terminal = ot_line_interactive(), editing = terminal && !dev;
#if defined(__aarch64__)
  const char* machine = "native arm64";
#elif defined(__x86_64__)
  const char* machine = "native x86-64";
#else
  const char* machine = "native";
#endif
  if (terminal)
    printf("otium repl (%s) - ^C interrupts, ^D exits, ,help for help\n", native ? machine : "vm");
  input in = {0};
  line_status status;
  while ((status = read_line(rt, &in, editing)) == LINE_READ || status == LINE_DISCARDED) {
    if (status == LINE_DISCARDED) in.length = 0;
    else if (!run_input(rt, &in, editing)) {
      free(in.text);
      return false;
    }
  }
  bool ok = status == LINE_END && !in.length;
  if (in.length) {
    size_t end, error_offset;
    const char* error;
    ot_scan_form(in.text, in.length, 0, &end, &error, &error_offset);
    fprintf(stderr, "<stdin>:%zu: %s\n", error_offset, error ? error : "incomplete input");
  }
  free(in.text);
  if (editing) ot_line_close();
  return ok;
}

/* The framed stdio server. An interrupted frame is answered with
 * "interrupted" and the server reads the next one. */
static bool stdio_server(ot_state* rt) {
  if (!ot_set_interrupt_handler(rt, "otium.dev/%stdio-interrupt")) return false;
  ot_value result;
  int status;
  bool ok;
  while (!(ok = ot_call(rt, "otium.dev/%stdio-run", NULL, 0, &result)) &&
         !ot_exit_status(rt, &status)) {
    if (!ot_interrupted(rt)) break;
    fputs("interrupted\n\x1eot> ", stdout);
    fflush(stdout);
  }
  ot_set_interrupt_handler(rt, NULL);
  return ok || failed(rt, "<server>");
}

static void print_gc_stats(ot_state* rt, const options* o) {
  const ot_stats s = ot_get_stats(rt);

  const struct {
    const char *title, *key;
    size_t bytes;
  } sizes[] = {{"allocated bytes", "allocated_bytes", s.heap_allocated_bytes},
               {"copied bytes", "copied_bytes", s.heap_copied_bytes},
               {"reclaimed bytes", "reclaimed_bytes", s.heap_reclaimed_bytes},
               {"heap used bytes", "used_bytes", s.heap_used},
               {"peak heap used bytes", "peak_used_bytes", s.heap_peak_used},
               {"heap capacity bytes", "capacity_bytes", s.heap_capacity},
               {"heap limit bytes", "limit_bytes", s.heap_limit}};

  const size_t count = sizeof(sizes) / sizeof(*sizes);
  if (o->gc_stats) {
    fprintf(stderr, "GC stats:\n  collections: %zu\n", s.collections);
    for (size_t i = 0; i < count; i++)
      fprintf(stderr, "  %s: %zu (%.2f MiB)\n", sizes[i].title, sizes[i].bytes,
              (double)sizes[i].bytes / (1024 * 1024));
    fprintf(stderr, "  collection time: %zu.%03zu ms\n  longest collection: %zu.%03zu ms\n",
            s.gc_microseconds / 1000, s.gc_microseconds % 1000, s.gc_longest_microseconds / 1000,
            s.gc_longest_microseconds % 1000);
  }
  if (o->gc_stats_json) {
    fprintf(stderr, "OTIUM_GC_STATS {\"collections\":%zu", s.collections);
    for (size_t i = 0; i < count; i++) fprintf(stderr, ",\"%s\":%zu", sizes[i].key, sizes[i].bytes);
    fprintf(stderr, ",\"gc_microseconds\":%zu,\"gc_longest_microseconds\":%zu}\n",
            s.gc_microseconds, s.gc_longest_microseconds);
  }
}

int main(int argc, char** argv) {
  options o;
  int status = parse_options(argc, argv, &o);
  if (status) return status < 0 ? 0 : status;
  if ((status = check_options(&o))) return status;
  ot_state* rt = ot_create(o.heap_init, 128 * 1024);
  if (!rt) {
    fputs("cannot initialize runtime\n", stderr);
    return 1;
  }
  if (!ot_set_heap_limit(rt, o.heap_max) || (o.max_depth && !ot_set_frame_limit(rt, o.max_depth))) {
    fprintf(stderr, "%s\n", ot_error(rt));
    ot_destroy(rt);
    return 1;
  }
  /* A WASM process gets no signals, so there is no ^C to catch. */
#ifndef __EMSCRIPTEN__
  struct sigaction action = {0}, previous;
  action.sa_handler = interrupt_handler;
  sigemptyset(&action.sa_mask);
  if (!signal_stack() || sigaction(SIGINT, &action, &previous)) {
    perror("sigaction");
    ot_destroy(rt);
    return 1;
  }
#endif
  ot_set_interrupt_flag(rt, &interrupt_requested);
  interrupt_runtime = rt;
  bool native = false;
#ifdef OTIUM_NATIVE
  /* Native code by default; --c.vm or OTIUM_VM=1 keeps the VM. */
  const char* vm = getenv("OTIUM_VM");
  native = !o.vm && !(vm && *vm && strcmp(vm, "0"));
  if (native && !ot_use_native(rt)) {
    fprintf(stderr, "cannot run native code: %s\n", ot_error(rt));
    ot_destroy(rt);
    return 1;
  }
#endif
  /* --c.unlock-core or OTIUM_UNLOCK_CORE=1 lets programs redefine core. */
  const char* unlock = getenv("OTIUM_UNLOCK_CORE");
  if (o.unlock_core || (unlock && *unlock && strcmp(unlock, "0"))) ot_unlock_core(rt);
  bool dev = o.dev_path != NULL;
  bool ok = ot_set_arguments(rt, o.script, (size_t)(argc - o.arguments),
                             (const char* const*)(argv + o.arguments));
  if (ok) ok = ot_load_expander(rt, OTIUM_LIBRARY_DIR);
  if (!ok) fprintf(stderr, "cannot load expander: %s\n", ot_error(rt));
  if (ok) {
    ok = ot_load_core(rt, OTIUM_LIBRARY_DIR);
    if (!ok) fprintf(stderr, "cannot load core: %s\n", ot_error(rt));
  }
  if (ok) ok = add_paths(rt, &o) || failed(rt, "<paths>");
  if (ok && (dev || o.server)) ok = load_dev(rt) || failed(rt, "<dev>");
  if (ok && dev && !(ok = start_dev(rt, &o))) dev = failed(rt, "<dev>");
  for (size_t i = 0; ok && i < o.load_count; i++) ok = load(rt, o.loads[i]);
  if (ok && o.script) ok = load(rt, o.script);
  if (ok && o.source) ok = evaluate(rt, o.source, strlen(o.source), "<expression>");
  if (ok && o.serve) {
    ot_value result;
    ok = ot_call(rt, "otium.dev/run", NULL, 0, &result) || failed(rt, "<dev>");
  }
  if (ok && o.server) ok = stdio_server(rt);
  if (ok && o.repl) ok = repl(rt, dev, native);
  ot_poll_interrupt(rt);
  status = ot_interrupted(rt) ? 130 : ok ? 0 : 1;
  bool exiting = ot_exit_status(rt, &status);
  /* Stopping the server calls into Otium, which clears the exit request. */
  if (dev) stop_dev(rt);
  print_gc_stats(rt, &o);
  if ((ok || exiting) && !ot_flush_ports(rt)) {
    status = ot_interrupted(rt) ? 130 : 1;
    if (!ot_interrupted(rt) && !ot_exit_status(rt, &status))
      fprintf(stderr, "cannot flush output ports: %s\n", ot_error(rt));
  }
#ifndef __EMSCRIPTEN__
  sigaction(SIGINT, &previous, NULL);
#endif
  interrupt_runtime = NULL;
  ot_destroy(rt);
  return status;
}
