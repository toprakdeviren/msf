/* msfdump — the library over sources, printed: a development driver.
 *
 *   msfdump [-a] TABLES (FILE | -e TEXT)     the tokens (-a: trivia too)
 *   msfdump -b TABLES -l LIST                time and a stream hash over many files
 *   msfdump -c TABLES (FILE | -l LIST)       the canonical token stream
 *   msfdump -s SPEC.lx                       the compiled spec (lxc -s)
 *   msfdump -m TABLES                        every diagnostic: severity and message
 *   msfdump -p SYNTAX (FILE | -e TEXT)       the syntax tree (the Swift lexer's tokens;
 *                                           LX_FIELDS=1: each child's field, `name:`)
 *   msfdump -pb SYNTAX -l LIST               the files that parse, the time; a report of
 *                                           the others in build/parse_failures.txt
 *                                           (LX_TREES=1: a tree hash per file on stderr)
 *   msfdump -pl SYNTAX -l LIST               every file's tree in one stream: `== path`, then
 *                                           `depth Kind` / `depth 'leaf'` lines in preorder
 *   msfdump -n TABLES -l LIST                every identifier of the files in one name table
 *                                           (names.h): how many, how many distinct, the time
 *   msfdump -pd SYNTAX -l LIST               every file's diagnostics, the lexer's, the parser's
 *                                           and the names', as swiftc writes them (-pu: what
 *                                           the names could not say; -pt: each expression's
 *                                           type; -pr: the result's records, contract.c)
 *   msfdump -nb SYNTAX -l LIST               each reference and its declarations
 *
 *   SYNTAX   SPEC.syntax compiled now, or --swift: the built-in build/gen/swift_syntax.gen.c
 *
 *   TABLES   SPEC.lx    compiled now, in memory (lxc)
 *            --swift    the built-in build/gen/swift.gen.c (what a product links)
 *
 * A list (-l) is a file a line: `path`, or `path<TAB>module<TAB>marks`, with comma-separated
 * marks: `partial` (its module has more files than listed), `joined` (its files are compiled
 * as one), `with:A+B` (the files of modules A and B are compiled alongside it).
 *
 * Every mode but the lexer's is a session of the library (frontend.h): what is here is how it
 * is printed. The environment is msfdump's (the library reads none of it):
 *   LX_SDK=DIR      the SDK's interfaces (MsfSessionOptions.sdk); LX_INDEX=DIR their index
 *   LX_TARGET="macOS 27.2"  the deployment target (else the SDK's)
 *   LX_CONFIG="arch=arm64,swift=6.0"  what `#if` asks; LX_DEFINE="DEBUG"  its flags (-D)
 *   LX_JOBS=N       the workers (LX_JOBS=1: one after another, for timing a single core)
 *   LX_STRICT_CONCURRENCY=1  concurrency checked completely (MSF_SESSION_STRICT_CONCURRENCY)
 *   LX_MAX_DEPTH=N  the parser's nesting limit (2000; 0: MSF_PARSER_DEFAULT_DEPTH)
 *   LX_NOFAST=1, LX_NOVALID=1  the lexer's fast paths off (-b: the stream hash must not change)
 *   LX_DIAGS=1 (-b) each diagnostic; LX_HINTS=a,b (-a) marks for the lexer (sorted here, a
 *   repeat dropped); LX_PARSE_ONLY=1 (-pd) the lexer's and the parser's only; LX_FILE_TIME=1
 *   (-pd) each file's binding time on stderr; LX_OPERATORS=1 the first file's operators. */
#include <encoding.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "contract.h"
#include "lexer/lexer.h"
#include "msf/frontend.h"
#include "msf/swift.h"
#include "parser/parser.h"

/* How deep the parser may nest here: the library's workers' stacks are 8 MB, as the main
   thread's: about 3400 levels; past this the file does not parse (MsfParserResult.too_deep). */
static int max_depth(void) {
  const char *n = getenv("LX_MAX_DEPTH");
  return n ? atoi(n) : 2000;
}

/* LX_JOBS=N: the workers; 0 (unset) one per core. */
static unsigned jobs(void) {
  const char *n = getenv("LX_JOBS");
  long v = n ? strtol(n, NULL, 10) : 0;
  return v >= 1 ? (unsigned)v : 0;
}

/* LX_TARGET="macOS 27.2": the target given; NULL none (the SDK's, when there is one). */
static const MsfSemaTarget *given_target(void) {
  static char platform[32];
  static MsfSemaTarget target;
  char version[32];
  const char *given = getenv("LX_TARGET");
  unsigned v[3] = {0, 0, 0};
  if (!given || sscanf(given, "%31s %31s", platform, version) != 2 ||
      sscanf(version, "%u.%u.%u", &v[0], &v[1], &v[2]) < 1)
    return NULL;
  target = (MsfSemaTarget){platform, {v[0], v[1], v[2]}};
  return &target;
}

static char *read_file(const char *path, size_t *len) {
  FILE *f = fopen(path, "rb");
  if (!f)
    die("cannot open %s", path);
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (n < 0 || (unsigned long)n > 0xFFFFFFFEul)
    die("%s: too large", path);
  char *buf = xrealloc(NULL, (size_t)n + 1);
  if (fread(buf, 1, (size_t)n, f) != (size_t)n)
    die("cannot read %s", path);
  buf[n] = '\0';
  fclose(f);
  *len = (size_t)n;
  return buf;
}

static const MsfLexerTables *tables(const char *arg) {
  if (strcmp(arg, "--swift") == 0)
    return &msf_lexer_tables_swift;
  return lxc_load(arg, NULL);
}

static void kind_name(const MsfLexerTables *t, const MsfLexerToken *x, char *out, size_t cap) {
  const MsfLexerKind *k = &t->kinds[x->kind];
  size_t n = (size_t)snprintf(out, cap, "%s", k->name);
  if (x->form && x->form < k->nforms && n < cap)
    n += (size_t)snprintf(out + n, cap - n, ".%s", k->forms[x->form]);
  for (uint32_t i = 0; i < k->nflags && n < cap; i++)
    if (x->flags & (1u << i))
      n += (size_t)snprintf(out + n, cap - n, ".%s", k->flags[i]);
}

static void aux_name(const MsfLexerTables *t, const MsfLexerToken *x, char *out, size_t cap) {
  const MsfLexerKind *k = &t->kinds[x->kind];
  out[0] = '\0';
  if (x->aux_table == MSF_LEXER_TABLE_KEYWORDS)
    snprintf(out, cap, "kw=%s", t->keywords[x->aux]);
  else if (x->aux_table >= 0)
    snprintf(out, cap, "%s",
             x->aux >= 0 ? t->entries[t->tables[x->aux_table].entries + (uint32_t)x->aux].key
                         : "custom");
  else if (k->value_name && x->value)
    snprintf(out, cap, "%s=%u", k->value_name, x->value);
}

/* Why the engine stopped early (a nonzero MsfLexerResult.internal_error, an MsfLexerStop). */
static const char *stop_reason(uint8_t stop) {
  switch ((MsfLexerStop)stop) {
  case MSF_LEXER_STOPPED_NO_PROGRESS:
    return "a rule made no progress";
  case MSF_LEXER_STOPPED_MODE_NOT_CLOSED:
    return "a mode did not close at the end";
  case MSF_LEXER_STOPPED_UNDECIDED:
    return "the matcher ran out of steps: whether a pattern matches is not known";
  case MSF_LEXER_STOPPED_TOO_LARGE:
    return "source length exceeded MSF_LEXER_MAX_SOURCE";
  case MSF_LEXER_STOPPED_INVALID_VALUE:
    return "an action or guard could not use its value";
  case MSF_LEXER_STOPPED_NO_REGION:
    return "an action tried to close a region that was not open";
  default:
    return "an unknown reason";
  }
}

static void print_text(const uint8_t *src, uint32_t pos, uint32_t len) {
  putchar('\'');
  uint32_t n = len > 40 ? 40 : len;
  while (n < len && (src[pos + n] & 0xC0) == 0x80) /* do not cut a scalar */
    n++;
  bool valid = decoder_is_valid_utf8(src + pos, n);
  for (uint32_t i = 0; i < n; i++) {
    uint8_t c = src[pos + i];
    if (c >= 0x80 && !valid)
      printf("\\x%02X", c);
    else if (c == '\n')
      fputs("\\n", stdout);
    else if (c == '\r')
      fputs("\\r", stdout);
    else if (c == '\t')
      fputs("\\t", stdout);
    else if (c < 0x20 || c == 0x7F)
      printf("\\x%02X", c);
    else
      putchar(c);
  }
  if (n < len)
    fputs("…", stdout);
  putchar('\'');
}

static double now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* A job's printed text, kept until its turn (src/driver/jobs.c). */
typedef struct {
  char *text;
  size_t size;
  FILE *file;
} Text;

static void text_open(Text *t) {
  t->text = NULL;
  t->size = 0;
  t->file = open_memstream(&t->text, &t->size);
  if (!t->file)
    die("cannot open a memory stream");
}

/* Writes the text out and frees it. */
static void text_put(Text *t, FILE *out) {
  fclose(t->file);
  fwrite(t->text, 1, t->size, out);
  free(t->text);
}

/* The values a hash folds, in order: a job collects them, take folds them into the hash of
   the whole list (FNV-1a over 32-bit words), so the hash is that of one file after another. */
typedef VEC(uint32_t) Words;

static uint64_t fold(uint64_t hash, const Words *words) {
  for (size_t i = 0; i < words->n; i++)
    hash = (hash ^ words->v[i]) * 1099511628211ull;
  return hash;
}

/* ── A list ───────────────────────────────────────────────────────────── */

/* A file of a list: its path and what the list says it is (MsfSourceOptions). */
typedef struct {
  char *path;
  MsfSourceOptions source;
} Listed;
typedef VEC(Listed) List;
typedef VEC(char *) Paths;

static bool has_mark(const char *marks, const char *mark) {
  size_t n = strlen(mark);
  for (const char *at = marks; at && *at; at = strchr(at, ',') ? strchr(at, ',') + 1 : NULL)
    if (strncmp(at, mark, n) == 0 && (at[n] == '\0' || at[n] == ','))
      return true;
  return false;
}

/* The files of a list (its text is cut in place). */
static List read_list_of(const char *list) {
  size_t n;
  char *text = read_file(list, &n);
  List listed = {0};
  for (char *path = strtok(text, "\n"); path; path = strtok(NULL, "\n")) {
    char *tab = strchr(path, '\t'), *mark = tab ? strchr(tab + 1, '\t') : NULL;
    if (tab)
      *tab = '\0';
    if (mark)
      *mark = '\0';
    const char *with = mark ? strstr(mark + 1, "with:") : NULL;
    Listed one = {path, {.module = tab ? tab + 1 : "",
                         .with = with ? xstrndup(with + 5, strcspn(with + 5, ",")) : "",
                         .partial = mark && has_mark(mark + 1, "partial"),
                         .joined = mark && has_mark(mark + 1, "joined")}};
    VPUSH(listed, one);
  }
  return listed;
}

static Paths read_list(const char *list) {
  List listed = read_list_of(list);
  Paths paths = {0};
  for (size_t i = 0; i < listed.n; i++)
    VPUSH(paths, listed.v[i].path);
  return paths;
}

/* ── A session ─────────────────────────────────────────────────────────── */

/* What a session's visits print with. */
typedef struct {
  MsfSession *session;
  const MsfParserTables *syntax;
  bool failed; /* -p: it does not parse */
  bool direct; /* single worker or single file: write straight to stdout */
} Run;

/* LX_CONFIG="arch=arm64,swift=6.0" and LX_DEFINE="DEBUG,X": what `#if` asks
   (MsfSessionOptions.config_values, config_flags). Kept for the process. */
static void config_given(MsfSessionOptions *options) {
  static MsfSemaConfigValue values[64];
  static const char *flags[64];
  static char config[4096], define[4096];
  static size_t nvalues, nflags;
  static bool read;
  if (!read) {
    read = true;
    snprintf(config, sizeof config, "%s", getenv("LX_CONFIG") ? getenv("LX_CONFIG") : "");
    snprintf(define, sizeof define, "%s", getenv("LX_DEFINE") ? getenv("LX_DEFINE") : "");
    for (char *item = strtok(config, ","); item && nvalues < 64; item = strtok(NULL, ",")) {
      char *equals = strchr(item, '=');
      if (!equals)
        die("LX_CONFIG: '%s' is no name=value", item);
      *equals = '\0';
      values[nvalues++] = (MsfSemaConfigValue){item, equals + 1};
    }
    for (char *item = strtok(define, ","); item && nflags < 64; item = strtok(NULL, ","))
      flags[nflags++] = item;
  }
  options->config_values = values;
  options->nconfig_values = nvalues;
  options->config_flags = flags;
  options->nconfig_flags = nflags;
}

static MsfSessionOptions options_for(const MsfParserTables *syntax, MsfStage stage) {
  MsfSessionOptions options = {.lexer = &msf_lexer_tables_swift, .parser = syntax,
                               .sema = &msf_sema_tables_swift, .stage = stage, .jobs = jobs(),
                               .max_depth = max_depth()};
  config_given(&options);
  const char *strict = getenv("LX_STRICT_CONCURRENCY"); /* swiftc's -strict-concurrency=complete */
  if (strict && strict[0] && strict[0] != '0')
    options.flags |= MSF_SESSION_STRICT_CONCURRENCY;
  const char *swift6 = getenv("LX_SWIFT_6"); /* swiftc's -swift-version 6 */
  if (swift6 && swift6[0] && swift6[0] != '0')
    options.flags |= MSF_SESSION_SWIFT_6;
  return options;
}

static MsfSession *session_of(const MsfSessionOptions *options) {
  MsfSession *session = msf_session_new(options);
  if (!session)
    die("out of memory (a session)");
  return session;
}

/* Add each file from the list to the session with its declared module and marks. */
static size_t add_list(MsfSession *session, const char *list) {
  List listed = read_list_of(list);
  for (size_t i = 0; i < listed.n; i++)
    if (msf_session_add_file(session, listed.v[i].path, &listed.v[i].source) < 0)
      die("out of memory (%s)", listed.v[i].path);
  return listed.n;
}

/* The session analyzed, each file to visit and take; a failure ends the run. */
static void run(Run *r, MsfFileVisit visit, MsfFileTake take) {
  if (msf_session_analyze_each(r->session, visit, take, r) != MSF_OK)
    die("%s", msf_session_error(r->session));
}

/* A job's printed text, written out in the files' order. */
static void put_text(void *context, uint32_t index, void *result) {
  if (!result)
    return;
  text_put(result, stdout);
  free(result);
}

/* LX_OPERATORS=1: the first file's operators, as it was parsed with them. */
static void show_operators(const MsfFile *file) {
  const MsfParserOptions *options = file->parse_options;
  if (file->index != 0 || !options || !getenv("LX_OPERATORS"))
    return;
  for (size_t i = 0; i < options->noperators; i++)
    fprintf(stderr, "operator %.*s level %d assoc %d\n", (int)options->operators[i].len,
            options->operators[i].text, options->operators[i].level, options->operators[i].assoc);
}

static const char *severity(MsfSeverity s) { return s == MSF_WARNING ? "warning" : "error"; }

/* The file's diagnostics of the stage, as swiftc writes them (the parser's failure aside). */
static void print_diagnostics(const MsfFile *file, MsfStage stage, FILE *out) {
  for (size_t k = 0; k < file->ndiagnostics; k++) {
    const MsfDiagnostic *d = &file->diagnostics[k];
    if (d->stage == stage && !d->parse_failure)
      fprintf(out, "%s:%u:%u: %s: %s\n", d->path, d->line, d->column, severity(d->severity),
              d->message);
  }
}

/* Why the file does not parse: `line:col: cannot parse at …`, or the nesting it stopped at
   (the parser's own words: msf_parser_failure_message). */
static void print_failure(const MsfParserTables *syntax, const MsfFile *file, FILE *out) {
  char message[1024];
  msf_parser_failure_message(syntax, &msf_lexer_tables_swift, file->text, file->lexed,
                             file->parsed, max_depth(), message, sizeof message);
  uint32_t line, column;
  msf_parser_failure_place(file->lexed, file->parsed, &line, &column);
  if (file->parsed->too_deep)
    fprintf(out, "%s\n", message);
  else
    fprintf(out, "%u:%u: %s\n", line, column, message);
}

/* ── The lexer's modes ─────────────────────────────────────────────────── */

typedef struct {
  MsfSession *session;
  const MsfLexerTables *tables;
  bool print_diags;
  uint64_t bytes, toks, diags, fast, invalid, errors, files, hash, *per;
  double secs;
} LexBench;

typedef struct {
  double secs;
  uint64_t bytes, toks, diags, fast;
  bool invalid, error;
  uint8_t internal_error;    /* MsfLexerStop */
  Words words;               /* each token's fields, then a value per diagnostic */
  VEC(int32_t) diag_kinds;   /* each diagnostic's index (-1: the engine's own) */
  Text report;               /* LX_DIAGS=1 */
} LexJob;

static void *bench_work(void *context, const MsfFile *file) {
  LexBench *b = context;
  const MsfLexerTables *t = b->tables;
  LexJob *job = xcalloc(1, sizeof *job);
  const MsfLexerResult *r = file->lexed;
  const uint8_t *src = file->text;
  uint32_t len = file->length;
  job->secs = file->parse_seconds;
  job->bytes = len;
  job->toks = r->ntoks;
  job->diags = r->ndiags;
  job->fast = r->fast_bytes;
  job->invalid = !r->valid_utf8;
  job->error = r->internal_error || r->out_of_memory;
  job->internal_error = r->internal_error;
  text_open(&job->report);
  for (size_t k = 0; k < r->ntoks; k++) {
    const MsfLexerToken *x = &r->toks[k];
    uint32_t f[9] = {x->pos, x->len, x->line, x->col, x->kind, x->form, x->flags, (uint32_t)x->aux,
                     x->value};
    for (int j = 0; j < 9; j++)
      VPUSH(job->words, f[j]);
  }
  for (size_t k = 0; k < r->ndiags; k++) {
    const MsfLexerDiag *d = &r->diags[k];
    VPUSH(job->words, d->pos * 131u + (uint32_t)d->diag + d->arg * 7919u);
    VPUSH(job->diag_kinds, d->diag);
    if (b->print_diags) {
      uint32_t a = d->pos > 30 ? d->pos - 30 : 0, e = d->pos + 30 < len ? d->pos + 30 : len;
      fprintf(job->report.file, "%s %s [", file->path,
              d->diag < 0 ? "internal" : t->diags[d->diag].name);
      for (uint32_t q = a; q < e; q++)
        fputc(src[q] == '\n' || src[q] == '\t' ? ' ' : src[q], job->report.file);
      fprintf(job->report.file, "]\n");
    }
  }
  return job;
}

static void bench_take(void *context, uint32_t index, void *result) {
  LexBench *b = context;
  LexJob *job = result;
  b->files++;
  b->secs += job->secs;
  b->bytes += job->bytes;
  b->toks += job->toks;
  b->diags += job->diags;
  b->fast += job->fast;
  b->invalid += job->invalid;
  b->errors += job->error;
  if (job->internal_error)
    fprintf(stderr, "internal error: %s (%s)\n", msf_session_place_path(b->session, index),
            stop_reason(job->internal_error));
  b->hash = fold(b->hash, &job->words);
  for (size_t k = 0; k < job->diag_kinds.n; k++)
    b->per[job->diag_kinds.v[k] + 1]++;
  text_put(&job->report, stdout);
  free(job->words.v);
  free(job->diag_kinds.v);
  free(job);
}

/* -b: a session that only lexes, each file's tokens hashed. */
static int bench(const MsfLexerTables *t, const char *list) {
  MsfSessionOptions options = options_for(&msf_parser_tables_swift, MSF_STAGE_LEX);
  options.lexer = t;
  LexBench b = {.session = session_of(&options), .tables = t,
                .print_diags = getenv("LX_DIAGS") != NULL, .hash = 1469598103934665603ull,
                .per = xcalloc(t->ndiags + 1, sizeof *b.per)};
  Paths paths = read_list(list);
  for (size_t i = 0; i < paths.n; i++)
    if (msf_session_add_file(b.session, paths.v[i], NULL) < 0)
      die("out of memory (%s)", paths.v[i]);
  msf_lexer_set_options(!getenv("LX_NOFAST"), !getenv("LX_NOVALID"));
  double wall = now();
  if (msf_session_analyze_each(b.session, bench_work, bench_take, &b) != MSF_OK)
    die("%s", msf_session_error(b.session));
  wall = now() - wall;
  printf("%llu files, %.1f MB, %llu tokens (trivia included), %llu diagnostics\n",
         (unsigned long long)b.files, b.bytes / 1e6, (unsigned long long)b.toks,
         (unsigned long long)b.diags);
  printf("%.1f ms, %.1f MB/s; plain runs skipped %.1f%% of the bytes; %llu files not valid "
         "UTF-8; %llu internal errors\n",
         b.secs * 1e3, b.bytes / 1e6 / b.secs, b.bytes ? 100.0 * b.fast / b.bytes : 0,
         (unsigned long long)b.invalid, (unsigned long long)b.errors);
  printf("%.1f ms on the clock, %u workers (the time above: each file's own, summed)\n",
         wall * 1e3, msf_jobs_workers(jobs()));
  printf("stream hash %016llx\n", (unsigned long long)b.hash);
  for (uint32_t k = 0; k <= t->ndiags; k++)
    if (b.per[k])
      printf("  %8llu  %s\n", (unsigned long long)b.per[k],
             k ? t->diags[k - 1].name : "internal: no rule matched");
  msf_session_free(b.session);
  return b.errors ? 1 : 0;
}

/* The syntax's bare_regex flag (Swift 6: the target is the latest Swift), for the canonical
   stream's parse. */
static uint32_t bare_regex_flag(void) {
  for (uint32_t i = 0; i < msf_parser_tables_swift.nflags; i++)
    if (strcmp(msf_parser_tables_swift.flags[i], "bare_regex") == 0)
      return 1u << i;
  return 0;
}

/* The canonical stream: `pos len kind [aux] nl` per
 * significant token, `D pos diag arg` per diagnostic. */
static char *canon(const MsfLexerTables *t, const uint8_t *u, size_t len, size_t *n) {
  MsfLexerResult r;
  if (getenv("LX_COMMENTS")) { /* the comments alone: `C pos len kind`;
                                  with LX_PARSE, lexed with the hints the parse gives */
    /* msf_parser_run's rounds, kept here: lexed with the hints so far, parsed, again while the parse
       hints at a new position; the last round's tokens, trivia and all */
    VEC(uint32_t) hints = {0};
    for (int round = 0; getenv("LX_PARSE") && t == &msf_lexer_tables_swift && round < MSF_PARSER_MAX_RELEXES; round++) {
      MsfLexerResult lexed;
      MsfParserResult parsed;
      MsfParserOptions options = {.flags = bare_regex_flag(), .max_depth = max_depth()};
      msf_lexer_run_hinted(t, u, (uint32_t)len, hints.v, hints.n, &lexed);
      msf_lexer_significant(t, u, &lexed);
      msf_parser_parse(&msf_parser_tables_swift, t, u, lexed.toks, lexed.ntoks, &options, &parsed);
      bool more = false;
      for (size_t i = 0; i < parsed.nhints; i++) {
        bool known = false;
        for (size_t k = 0; k < hints.n && !known; k++)
          known = hints.v[k] == parsed.hints[i];
        if (!known) {
          VPUSH(hints, parsed.hints[i]);
          more = true;
        }
      }
      msf_parser_free(&parsed);
      msf_lexer_free(&lexed);
      if (!more)
        break;
      for (size_t i = 1; i < hints.n; i++) /* ascending */
        for (size_t k = i; k > 0 && hints.v[k - 1] > hints.v[k]; k--) {
          uint32_t x = hints.v[k];
          hints.v[k] = hints.v[k - 1];
          hints.v[k - 1] = x;
        }
    }
    msf_lexer_run_hinted(t, u, (uint32_t)len, hints.v, hints.n, &r);
    free(hints.v);
    size_t cap = 64 + r.ntoks * 48, k = 0;
    char *b = xrealloc(NULL, cap);
    for (size_t i = 0; i < r.ntoks; i++) {
      const MsfLexerToken *x = &r.toks[i];
      char kn[96];
      kind_name(t, x, kn, sizeof kn);
      if (strncmp(kn, "comment", 7) == 0)
        k += (size_t)snprintf(b + k, cap - k, "C %u %u %s\n", x->pos, x->len, kn);
    }
    msf_lexer_free(&r);
    *n = k;
    return b;
  }
  if (getenv("LX_PARSE") && t == &msf_lexer_tables_swift) { /* lexed as the parser has it read:
                                                          a bare regex where it hints */
    MsfParserResult parsed;
    MsfParserOptions options = {.flags = bare_regex_flag(), .max_depth = max_depth()};
    msf_parser_run(&msf_parser_tables_swift, t, u, (uint32_t)len, &options, &r, &parsed);
    if (r.out_of_memory || parsed.out_of_memory)
      die("out of memory (-c)");
    msf_parser_free(&parsed);
  } else {
    msf_lexer_run(t, u, (uint32_t)len, &r);
    msf_lexer_significant(t, u, &r);
  }
  size_t cap = 64 + r.ntoks * 64 + r.ndiags * 48, k = 0;
  char *b = xrealloc(NULL, cap);
  if (r.internal_error || r.out_of_memory)
    k += (size_t)snprintf(b + k, cap - k, "FAILED\n");
  for (size_t i = 0; i < r.ntoks; i++) {
    const MsfLexerToken *x = &r.toks[i];
    char kn[96], an[64];
    kind_name(t, x, kn, sizeof kn);
    aux_name(t, x, an, sizeof an);
    k += (size_t)snprintf(b + k, cap - k, "%u %u %s%s%s %u\n", x->pos, x->len, kn, *an ? " " : "",
                          an, x->nl);
  }
  for (size_t i = 0; i < r.ndiags; i++) {
    const MsfLexerDiag *d = &r.diags[i];
    k += (size_t)snprintf(b + k, cap - k, "D %u %s %u\n", d->pos,
                          d->diag < 0 ? "internal" : t->diags[d->diag].name,
                          d->arg_kind ? d->arg : 0);
  }
  msf_lexer_free(&r);
  *n = k;
  return b;
}

typedef struct {
  const MsfLexerTables *tables;
  Paths paths;
} CanonList;

/* A file's line: the hash of its canonical stream, and its path; LX_STREAMS=1: `== path`
   and the stream itself. */
static void *canon_work(void *context, size_t index) {
  CanonList *c = context;
  size_t n, len;
  char *src = read_file(c->paths.v[index], &len);
  char *b = canon(c->tables, (const uint8_t *)src, len, &n);
  if (getenv("LX_STREAMS")) {
    char *whole;
    if (asprintf(&whole, "== %s\n%.*s", c->paths.v[index], (int)n, b) < 0)
      die("out of memory");
    free(b);
    free(src);
    return whole;
  }
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < n; i++)
    h = (h ^ (uint8_t)b[i]) * 1099511628211ull;
  free(b);
  free(src);
  char *line;
  if (asprintf(&line, "%016llx %s\n", (unsigned long long)h, c->paths.v[index]) < 0)
    die("out of memory");
  return line;
}

static void canon_take(void *context, size_t index, void *result) {
  fputs(result, stdout);
  free(result);
}

static int canon_main(const MsfLexerTables *t, const char *list, const char *file) {
  if (file) {
    size_t n, len;
    char *src = read_file(file, &len);
    char *b = canon(t, (const uint8_t *)src, len, &n);
    fwrite(b, 1, n, stdout);
    return 0;
  }
  CanonList c = {t, read_list(list)};
  if (!msf_jobs_run(jobs(), c.paths.n, NULL, 0, canon_work, canon_take, &c))
    die("cannot start a worker thread");
  return 0;
}

/* -n: the files' identifiers into one table, one file after another (a table is one
   thread's); the time of the table alone. */
static int names_main(const MsfLexerTables *t, const char *list) {
  Paths paths = read_list(list);
  int kind = -1, backtick = -1;
  for (uint32_t k = 0; k < t->nkinds && kind < 0; k++)
    if (strcmp(t->kinds[k].name, "identifier") == 0)
      kind = (int)k;
  if (kind < 0)
    die("the tables have no identifier kind");
  for (uint16_t f = 0; f < t->kinds[kind].nforms; f++)
    if (strcmp(t->kinds[kind].forms[f], "backtick") == 0)
      backtick = f;
  MsfNames names;
  msf_names_init(&names);
  uint64_t identifiers = 0;
  double secs = 0;
  for (size_t p = 0; p < paths.n; p++) {
    size_t len;
    char *src = read_file(paths.v[p], &len);
    MsfLexerResult lexed;
    msf_lexer_run(t, (const uint8_t *)src, (uint32_t)len, &lexed);
    int32_t *ids = malloc((lexed.ntoks ? lexed.ntoks : 1) * sizeof *ids);
    double t0 = now();
    if (!ids || !msf_names_of_tokens(&names, (const uint8_t *)src, &lexed, (uint16_t)kind, backtick, ids))
      die("out of memory");
    secs += now() - t0;
    for (size_t i = 0; i < lexed.ntoks; i++)
      identifiers += ids[i] >= 0;
    free(ids);
    msf_lexer_free(&lexed);
    free(src);
  }
  printf("%llu identifiers, %zu distinct names (%.1f MB of text), %.1f ms in the table\n",
         (unsigned long long)identifiers, names.count, names.text_size / 1e6, secs * 1e3);
  msf_names_free(&names);
  return 0;
}

/* ── Syntax trees ─────────────────────────────────────────────────────── */

static const MsfParserTables *syntax_tables(const char *arg) {
  if (strcmp(arg, "--swift") == 0)
    return &msf_parser_tables_swift;
  return syntax_load(arg, &msf_lexer_tables_swift);
}

/* A walk's place: a node, its depth, the next of its children. */
typedef struct {
  uint32_t id, next;
  int depth;
} Visit;

static void print_leaf(const uint8_t *src, const MsfLexerToken *toks, const MsfParserNode *node) {
  const MsfLexerToken *t = &toks[node->first];
  printf("'"); /* ' and \ escaped with \; a line break is a space */
  for (uint32_t k = 0; k < (node->length ? node->length : t->len); k++) {
    uint8_t c = src[t->pos + k];
    if (c == '\'' || c == '\\')
      putchar('\\');
    putchar(c == '\n' ? ' ' : c);
  }
  printf("'");
}

/* A node all of whose children are leaves is written on one line. A stack of its own: a tree
   (a folded chain) can be deeper than the parser's rules nested. */
static void print_node(const MsfParserTables *syntax, const uint8_t *src, const MsfLexerToken *toks,
                       const MsfParserResult *r, uint32_t root, int depth) {
  const char *show_fields = getenv("LX_FIELDS"); /* LX_FIELDS=1: a child's field before it */
  Visit *stack = xcalloc(r->nnodes + 1, sizeof *stack);
  size_t n = 0;
  if (r->nodes[root].kind == MSF_PARSER_LEAF)
    print_leaf(src, toks, &r->nodes[root]);
  else {
    printf("(%s", syntax->nodes[r->nodes[root].kind]);
    stack[n++] = (Visit){root, 0, depth};
  }
  while (n) {
    Visit *v = &stack[n - 1];
    const MsfParserNode *node = &r->nodes[v->id];
    if (v->next == node->nkids) {
      printf(")");
      n--;
      continue;
    }
    bool flat = true;
    for (uint32_t k = 0; k < node->nkids; k++)
      flat &= r->nodes[r->kids[node->kids + k]].kind == MSF_PARSER_LEAF;
    uint32_t kid = r->kids[node->kids + v->next++];
    if (flat)
      putchar(' ');
    else
      printf("\n%*s", 2 * (v->depth + 1), "");
    uint16_t field = r->nodes[kid].field;
    if (field && show_fields && *show_fields)
      printf("%s:", syntax->fields[field - 1]);
    if (r->nodes[kid].kind == MSF_PARSER_LEAF)
      print_leaf(src, toks, &r->nodes[kid]);
    else {
      printf("(%s", syntax->nodes[r->nodes[kid].kind]);
      stack[n] = (Visit){kid, 0, v->depth + 1};
      n++;
    }
  }
  free(stack);
}

/* -p: the file's tree, then the parse's diagnostics; why it fails when it does not parse. One
   file: the visit runs on the calling thread, and prints. */
static void *tree_visit(void *context, const MsfFile *file) {
  Run *r = context;
  show_operators(file);
  if (!file->parsed_ok) {
    print_failure(r->syntax, file, stdout);
    r->failed = true;
    return NULL;
  }
  if (file->parsed->root >= 0)
    print_node(r->syntax, file->text, file->lexed->toks, file->parsed, (uint32_t)file->parsed->root, 0);
  printf("\n");
  print_diagnostics(file, MSF_STAGE_PARSE, stdout);
  if (file->lexed->hints_unmet)
    fprintf(stderr, "msfdump: hints swallowed: %u (a mark cut a token, then no token started there)\n",
            file->lexed->hints_unmet);
  return NULL;
}

static int tree_main(const MsfParserTables *syntax, const char *file, const char *text) {
  MsfSessionOptions options = options_for(syntax, MSF_STAGE_PARSE);
  options.flags |= MSF_SESSION_DIAGNOSTICS;
  Run r = {session_of(&options), syntax, false, false};
  if ((text ? msf_session_add_source(r.session, "-e", text, strlen(text), NULL)
            : msf_session_add_file(r.session, file, NULL)) < 0)
    die("out of memory");
  run(&r, tree_visit, NULL);
  msf_session_free(r.session);
  return r.failed ? 1 : 0;
}

/* -pl: every file's tree in one stream: `== path`, then a line per node in preorder: its depth
   and kind, or its depth and a leaf ('text', escaped as -p writes it). LX_NO_LEAVES=1 leaves
   the leaves out. A file that does not parse has no lines.
   LX_RANGES=1: each line of -pl ends in ` @from-to`, the node's byte range (a leaf's own part
   of its token; a node's from its first token's start to its last token's end). */
static void list_range(const MsfLexerToken *toks, size_t ntoks, const MsfParserNode *node, FILE *out) {
  static int ranges = -1;
  if (ranges < 0)
    ranges = getenv("LX_RANGES") != NULL;
  if (!ranges)
    return;
  uint32_t from = node->first < ntoks ? toks[node->first].pos : toks[ntoks - 1].pos;
  uint32_t to = from;
  if (node->kind == MSF_PARSER_LEAF)
    to = from + (node->length ? node->length : toks[node->first].len);
  else if (node->end > node->first && node->end <= ntoks)
    to = toks[node->end - 1].pos + toks[node->end - 1].len;
  fprintf(out, " @%u-%u", from, to);
}

/* A stack of its own, as print_node. */
static void list_node(const MsfParserTables *syntax, const uint8_t *src, const MsfLexerToken *toks,
                      size_t ntoks, const MsfParserResult *r, uint32_t root, int depth, bool leaves,
                      FILE *out) {
  Visit *stack = xcalloc(r->nnodes + 1, sizeof *stack);
  size_t n = 0;
  stack[n++] = (Visit){root, 0, depth};
  while (n) {
    Visit v = stack[--n];
    const MsfParserNode *node = &r->nodes[v.id];
    if (node->kind == MSF_PARSER_LEAF) {
      if (!leaves)
        continue;
      fprintf(out, "%d '", v.depth);
      const MsfLexerToken *t = &toks[node->first];
      for (uint32_t k = 0; k < (node->length ? node->length : t->len); k++) {
        uint8_t c = src[t->pos + k];
        if (c == '\'' || c == '\\')
          fputc('\\', out);
        fputc(c == '\n' || c == '\r' ? ' ' : c, out);
      }
      fputc('\'', out);
      list_range(toks, ntoks, node, out);
      fputc('\n', out);
      continue;
    }
    fprintf(out, "%d %s", v.depth, syntax->nodes[node->kind]);
    list_range(toks, ntoks, node, out);
    fputc('\n', out);
    for (uint32_t k = node->nkids; k-- > 0;) /* the first child on top */
      stack[n++] = (Visit){r->kids[node->kids + k], 0, v.depth + 1};
  }
  free(stack);
}

static void *tree_list_visit(void *context, const MsfFile *file) {
  Run *r = context;
  show_operators(file);
  Text *out = xcalloc(1, sizeof *out);
  text_open(out);
  fprintf(out->file, "== %s\n", file->path);
  if (file->parsed_ok && file->parsed->root >= 0)
    list_node(r->syntax, file->text, file->lexed->toks, file->lexed->ntoks, file->parsed,
              (uint32_t)file->parsed->root, 0, !getenv("LX_NO_LEAVES"), out->file);
  return out;
}

static int tree_list(const MsfParserTables *syntax, const char *list) {
  MsfSessionOptions options = options_for(syntax, MSF_STAGE_PARSE);
  Run r = {session_of(&options), syntax, false, false};
  add_list(r.session, list);
  run(&r, tree_list_visit, put_text);
  msf_session_free(r.session);
  return 0;
}

typedef struct {
  MsfSession *session;
  const MsfParserTables *syntax;
  uint64_t files, parsed_ok, nodes, hash, unmet_files;
  double secs;
  FILE *report;
} TreeBench;

typedef struct {
  double secs;
  bool ok;
  uint32_t hints_unmet; /* the last lexing round's (MsfLexerResult.hints_unmet) */
  uint64_t nodes, file_hash;
  Words words;  /* each node's kind, first, end, number of kids */
  Text failure; /* why it does not parse */
} TreeJob;

static void *tree_bench_visit(void *context, const MsfFile *file) {
  const TreeBench *pass = context;
  show_operators(file);
  TreeJob *job = xcalloc(1, sizeof *job);
  text_open(&job->failure);
  const MsfParserResult *parsed = file->parsed;
  job->secs = file->parse_seconds; /* the lexer's time too, when a hint makes it run again */
  job->nodes = parsed->nnodes;
  job->hints_unmet = file->lexed->hints_unmet;
  for (size_t k = 0; k < parsed->nnodes; k++) { /* the trees, to see that a change kept them */
    const MsfParserNode *x = &parsed->nodes[k];
    uint32_t f[4] = {(uint32_t)x->kind, x->first, x->end, x->nkids};
    for (int j = 0; j < 4; j++)
      VPUSH(job->words, f[j]);
  }
  job->file_hash = fold(1469598103934665603ull, &job->words);
  job->ok = parsed->ok;
  if (!parsed->ok) {
    fprintf(job->failure.file, "%s:", file->path);
    print_failure(pass->syntax, file, job->failure.file);
  }
  return job;
}

static void tree_bench_take(void *context, uint32_t index, void *result) {
  TreeBench *pass = context;
  TreeJob *job = result;
  const char *path = msf_session_place_path(pass->session, index);
  pass->files++;
  pass->secs += job->secs;
  pass->nodes += job->nodes;
  pass->parsed_ok += job->ok;
  if (job->hints_unmet) {
    pass->unmet_files++;
    fprintf(stderr, "hints swallowed: %u %s\n", job->hints_unmet, path);
  }
  pass->hash = fold(pass->hash, &job->words);
  if (getenv("LX_TREES")) /* a hash per file: which trees a change moved */
    fprintf(stderr, "%016llx %s\n", (unsigned long long)job->file_hash, path);
  text_put(&job->failure, pass->report);
  free(job->words.v);
  free(job);
}

/* -pb: how many files parse, the time, a hash of the trees. */
static int tree_bench(const MsfParserTables *syntax, const char *list) {
  MsfSessionOptions options = options_for(syntax, MSF_STAGE_PARSE);
  TreeBench pass = {.session = session_of(&options), .syntax = syntax, .hash = 1469598103934665603ull,
                    .report = fopen("build/parse_failures.txt", "w")};
  if (!pass.report)
    die("cannot write build/parse_failures.txt");
  double wall = now();
  add_list(pass.session, list);
  if (msf_session_analyze_each(pass.session, tree_bench_visit, tree_bench_take, &pass) != MSF_OK)
    die("%s", msf_session_error(pass.session));
  wall = now() - wall;
  fclose(pass.report);
  printf("%llu of %llu files parse (%.1f%%), %llu nodes, %.1f ms lexing and parsing, tree hash "
         "%016llx\n",
         (unsigned long long)pass.parsed_ok, (unsigned long long)pass.files,
         pass.files ? 100.0 * pass.parsed_ok / pass.files : 0, (unsigned long long)pass.nodes,
         pass.secs * 1e3, (unsigned long long)pass.hash);
  if (pass.unmet_files)
    printf("%llu files where a mark cut a token and then none started there (hints swallowed)\n",
           (unsigned long long)pass.unmet_files);
  printf("%.1f ms on the clock with the operators' pass, %u workers (the time above: each "
         "file's own, summed)\n",
         wall * 1e3, msf_jobs_workers(jobs()));
  msf_session_free(pass.session);
  return 0;
}

/* ── Names bound ──────────────────────────────────────────────────────── */

/* -nb: each file's names bound (spec/swift/sema): `== path`, then a line per reference,
   `line:col name -> line:col,…` (its declarations' names; `path:line:col` in another file
   of its module; `external`: what is outside, alone when nothing is found, or with a set it
   is one of). A file that does not parse has none. With a module column, a module's files
   are bound together (sema.h: two passes); a file without a module is bound alone. */
static void print_bindings(const MsfSession *session, size_t file, const MsfLexerToken *tokens,
                           const MsfSemaResult *bound, const MsfNames *names, FILE *out) {
  for (size_t r = 0; r < bound->nrefs; r++) {
    const MsfSemaRef *ref = &bound->refs[r];
    const MsfLexerToken *t = &tokens[ref->token];
    uint32_t len = 0; /* a reference the solver made without a name (`f(x).code`'s member, an
                         operator): none to write */
    const uint8_t *text = ref->name == MSF_SEMA_NO_NAME ? (const uint8_t *)""
                                                        : msf_names_text(names, ref->name, &len);
    fprintf(out, "%u:%u %.*s -> ", t->line, t->col, (int)len, (const char *)text);
    if (ref->count == 0)
      fputs("external", out);
    for (uint32_t k = 0; k < ref->count; k++) {
      uint32_t target = bound->targets[ref->first + k];
      const char *comma = k ? "," : "";
      if (target == MSF_SEMA_OUTSIDE) {
        fprintf(out, "%sexternal", comma);
      } else if (msf_sema_is_place(target)) {
        const MsfSemaPlace *p = &bound->places[msf_sema_place_index(target)];
        if (p->file == file)
          fprintf(out, "%s%u:%u", comma, p->line, p->col);
        else if (p->file < msf_session_count(session) || p->line != 0) /* another file's, an
                                                                          interface's (LX_SDK) */
          fprintf(out, "%s%s:%u:%u", comma, msf_session_place_path(session, p->file), p->line, p->col);
        else /* the module an interface is */
          fprintf(out, "%s%s", comma, msf_session_place_path(session, p->file));
      } else {
        const MsfLexerToken *d = &tokens[bound->decls[target].token];
        fprintf(out, "%s%u:%u", comma, d->line, d->col);
      }
    }
    fputc('\n', out);
  }
}

static void *bind_list_visit(void *context, const MsfFile *file) {
  Run *r = context;
  show_operators(file);
  Text *out = xcalloc(1, sizeof *out);
  text_open(out);
  fprintf(out->file, "== %s\n", file->path);
  if (file->bound && file->bound_ok)
    print_bindings(r->session, file->index, file->lexed->toks, file->bound, file->names, out->file);
  else if (file->bound && file->bound->too_deep)
    fprintf(out->file, "not bound: nested more than %d levels deep\n", MSF_SEMA_MAX_DEPTH);
  return out;
}

/* -nb: a module's files bound together (MSF_SESSION_MODULES); with LX_SDK, what each imports
   read from the SDK's interfaces. */
static int bind_list(const MsfParserTables *syntax, const char *list) {
  MsfSessionOptions options = options_for(syntax, MSF_STAGE_BIND);
  options.flags |= MSF_SESSION_MODULES;
  options.sdk = getenv("LX_SDK");
  options.index = getenv("LX_INDEX");
  options.target = given_target();
  Run r = {session_of(&options), syntax, false, false};
  add_list(r.session, list);
  run(&r, bind_list_visit, put_text);
  msf_session_free(r.session);
  return 0;
}

/* -pu: what the names could not say instead of the diagnostics, and how many of each why. */
static bool unknowns_mode;
static bool types_mode; /* -pt: each expression's type instead of the diagnostics */
static bool contract_mode; /* -pr: the result's records as the API gives them (contract.c) */

/* A type as Swift writes it: Name<A, B>, `?` per optional, `.Type` for the type itself; a
   type parameter by its name; `~` before a guess. */
static void ty_text(const MsfSemaResult *r, const MsfNames *names, MsfSemaTy t, FILE *out);

static bool ty_text_known(MsfSemaTy t) {
  return t.kind != MSF_SEMA_TY_NONE && t.kind != MSF_SEMA_TY_UNRESOLVED_REF &&
         t.kind != MSF_SEMA_TY_UNRESOLVED_CALL;
}

/* One of a list's types (", " before it but the first: *first); a pack's elements
   (MsfSemaTy.pack) each in its place. */
static void listed_text(const MsfSemaResult *r, const MsfNames *names, MsfSemaTy t, bool *first, FILE *out) {
  bool pack = t.kind == MSF_SEMA_TY_TUPLE && t.pack;
  for (uint32_t i = 0; i < (pack ? t.nargs : 1); i++) {
    if (!*first)
      fputs(", ", out);
    *first = false;
    MsfSemaTy one = pack ? r->tyargs[t.args + i] : t;
    if (pack || ty_text_known(one))
      ty_text(r, names, one, out);
    else
      fputc('_', out);
  }
}

static void ty_text(const MsfSemaResult *r, const MsfNames *names, MsfSemaTy t, FILE *out) {
  if (t.kind == MSF_SEMA_TY_TUPLE && t.pack && t.nargs == 1) {
    ty_text(r, names, r->tyargs[t.args], out);
    return;
  }
  if (t.guess) {
    fputc('~', out);
    t.guess = false;
  }
  switch (t.kind) {
  case MSF_SEMA_TY_OPTIONAL: {
    if (t.nargs != 1)
      return;
    MsfSemaTy inner = r->tyargs[t.args];
    inner.guess = false;
    bool wrap = inner.kind == MSF_SEMA_TY_FUNCTION || inner.kind == MSF_SEMA_TY_OPAQUE ||
                (inner.kind == MSF_SEMA_TY_GENERIC_PARAM && inner.implicit_some) ||
                (inner.kind == MSF_SEMA_TY_EXISTENTIAL && inner.nargs >= 2);
    if (wrap)
      fputc('(', out);
    ty_text(r, names, inner, out);
    if (wrap)
      fputc(')', out);
    fputc('?', out);
    return;
  }
  case MSF_SEMA_TY_METATYPE: {
    if (t.nargs != 1)
      return;
    MsfSemaTy inner = r->tyargs[t.args];
    inner.guess = false;
    bool wrap = inner.kind == MSF_SEMA_TY_FUNCTION || inner.kind == MSF_SEMA_TY_OPAQUE ||
                (inner.kind == MSF_SEMA_TY_GENERIC_PARAM && inner.implicit_some) ||
                (inner.kind == MSF_SEMA_TY_EXISTENTIAL && inner.nargs >= 2);
    if (wrap)
      fputc('(', out);
    ty_text(r, names, inner, out);
    if (wrap)
      fputc(')', out);
    fputs(t.metatype_kind == MSF_SEMA_METATYPE_PROTOCOL ? ".Protocol" : ".Type", out);
    return;
  }
  case MSF_SEMA_TY_OPAQUE:
    if (t.nargs != 1)
      return;
    fputs("some ", out);
    {
      MsfSemaTy inner = r->tyargs[t.args];
      inner.guess = false;
      ty_text(r, names, inner, out);
    }
    return;
  case MSF_SEMA_TY_PACK_EXPANSION:
    if (t.nargs == 1) {
      fputs("repeat ", out);
      MsfSemaTy inner = r->tyargs[t.args];
      inner.guess = false;
      ty_text(r, names, inner, out);
    }
    return;
  case MSF_SEMA_TY_DEPENDENT_MEMBER: {
    if (t.nargs != 1)
      return;
    uint32_t mlen = 0;
    const uint8_t *mtext = msf_sema_name_shown(names, t.name, &mlen);
    MsfSemaTy base = r->tyargs[t.args];
    base.guess = false;
    ty_text(r, names, base, out);
    fputc('.', out);
    if (mtext)
      fwrite(mtext, 1, mlen, out);
    return;
  }
  case MSF_SEMA_TY_EXISTENTIAL:
    if (t.nargs == 1) {
      MsfSemaTy inner = r->tyargs[t.args];
      inner.guess = false;
      ty_text(r, names, inner, out);
      return;
    }
    if (t.nargs >= 2) {
      fputs("any ", out);
      for (uint32_t i = 0; i < t.nargs; i++) {
        if (i)
          fputs(" & ", out);
        MsfSemaTy m = r->tyargs[t.args + i];
        m.guess = false;
        ty_text(r, names, m, out);
      }
      return;
    }
    break;
  case MSF_SEMA_TY_FUNCTION:
    if (!t.nargs)
      return;
    fputc('(', out);
    {
      bool first = true;
      for (uint32_t i = 0; i + 1 < t.nargs - t.thrown; i++) {
        uint32_t before_length, after_length;
        const uint8_t *before = msf_sema_param_words(names, t, i, false, &before_length);
        const uint8_t *after = msf_sema_param_words(names, t, i, true, &after_length);
        if (r->tyargs[t.args + i].kind == MSF_SEMA_TY_TUPLE && r->tyargs[t.args + i].pack) {
          listed_text(r, names, r->tyargs[t.args + i], &first, out);
          continue;
        }
        if (!first)
          fputs(", ", out);
        first = false;
        if (before)
          fprintf(out, "%.*s ", (int)before_length, (const char *)before);
        MsfSemaTy a = r->tyargs[t.args + i];
        a.guess = false;
        ty_text(r, names, a, out);
        if (after)
          fwrite(after, 1, after_length, out);
      }
    }
    fputc(')', out);
    for (uint32_t e = 0; e < msf_sema_tables_swift.neffects; e++)
      if (t.effects >> e & 1)
        fprintf(out, " %.*s", (int)msf_sema_tables_swift.effects[e].nword,
                msf_sema_tables_swift.text + msf_sema_tables_swift.effects[e].word);
    {
      uint32_t arrow_length = 0;
      const uint8_t *arrow = msf_sema_function_arrow(&msf_sema_tables_swift, &arrow_length);
      fprintf(out, " %.*s ", (int)arrow_length, arrow ? (const char *)arrow : "");
      MsfSemaTy res = r->tyargs[t.args + t.nargs - t.thrown - 1];
      res.guess = false;
      ty_text(r, names, res, out);
    }
    return;
  case MSF_SEMA_TY_TUPLE:
    if (!t.nargs) {
      uint32_t len = 0;
      const uint8_t *text = msf_sema_name_shown(names, t.name, &len);
      if (text && len)
        fwrite(text, 1, len, out);
      else
        fputs("()", out);
      return;
    }
    fputc('(', out);
    for (uint32_t i = 0; i < t.nargs; i++) {
      uint32_t label_length;
      const uint8_t *label = msf_sema_tuple_label(names, t, i, &label_length);
      if (i)
        fputs(", ", out);
      if (label)
        fprintf(out, "%.*s: ", (int)label_length, (const char *)label);
      MsfSemaTy a = r->tyargs[t.args + i];
      a.guess = false;
      ty_text(r, names, a, out);
    }
    fputc(')', out);
    return;
  default:
    break;
  }

  uint32_t len = 0;
  const uint8_t *text = msf_sema_name_shown(names, t.name, &len);
  if (!text)
    return;
  if (t.kind == MSF_SEMA_TY_GENERIC_PARAM && t.pack)
    fputs("each ", out);
  if (t.outer && t.outer <= t.nargs && !getenv("LX_PT_LAST")) {
    uint32_t dot = len;
    while (dot > 0 && text[dot - 1] != '.')
      dot--;
    fwrite(text, 1, dot ? dot - 1 : 0, out);
    fputc('<', out);
    for (uint32_t i = 0; i < t.outer; i++) {
      if (i)
        fputs(", ", out);
      ty_text(r, names, r->tyargs[t.args + i], out);
    }
    fputc('>', out);
    fwrite(text + dot - (dot ? 1 : 0), 1, len - dot + (dot ? 1 : 0), out);
  } else {
    uint32_t from = 0;
    for (uint32_t i = 0; getenv("LX_PT_LAST") && t.kind == MSF_SEMA_TY_NOMINAL && i < len; i++)
      if (text[i] == '.')
        from = i + 1;
    fwrite(text + from, 1, len - from, out);
  }
  if (t.nargs > t.outer) {
    fputc('<', out);
    bool first = true;
    for (uint32_t i = t.outer; i < t.nargs; i++)
      listed_text(r, names, r->tyargs[t.args + i], &first, out);
    fputc('>', out);
  }
}

/* Optional -pt metadata read from the final relexed stream. */
static void print_string_ranges(const MsfLexerResult *lexed, FILE *out) {
  VEC(const MsfLexerToken *) starts = {0};
  for (size_t index = 0; index < lexed->ntoks; index++) {
    const MsfLexerToken *token = &lexed->toks[index];
    if (token->kind == SWIFTK_string_begin) {
      VPUSH(starts, token);
    } else if (token->kind == SWIFTK_string_end && starts.n) {
      const MsfLexerToken *start = starts.v[--starts.n];
      if (token->len)
        fprintf(out, "S %u:%u-%u:%u\n", start->line, start->col, token->line, token->col);
    }
  }
  free(starts.v);
}

/* -pt: each node with one known type, the starts of its first and last tokens, and its type. */
static void print_expr_types(const MsfSemaResult *bound, const MsfNames *names, const MsfLexerResult *lexed,
                             const MsfParserResult *parsed, FILE *out) {
  if (getenv("LX_PT_STRING_RANGES"))
    print_string_ranges(lexed, out);
  for (size_t id = 0; id < bound->nexpr_tys; id++) {
    MsfSemaTy t = bound->expr_tys[id];
    const MsfParserNode *n = &parsed->nodes[id];
    if (t.kind == MSF_SEMA_TY_NONE || t.calls || n->end <= n->first)
      continue;
    uint32_t from = bound->expr_from && bound->expr_from[id] ? bound->expr_from[id] - 1 : n->first;
    const MsfLexerToken *a = &lexed->toks[from], *z = &lexed->toks[n->end - 1]; /* a chain's step: of
                                                                            the chain up to it */
    fprintf(out, "%u:%u-%u:%u ", a->line, a->col, z->line, z->col);
    ty_text(bound, names, t, out);
    fputc('\n', out);
  }
}

static size_t unknown_counts[MSF_SEMA_NUNKNOWNS], unknown_files, unknown_files_open;

static const char *const unknown_whys[MSF_SEMA_NUNKNOWNS] = {
    "open world (not all it imports known: names, calls, members not checked)",
    "not found (what is outside not all known)",
    "candidates may be more, outside (a type's members not all known)",
    "found on a type that is a guess",
    "member of what has a type not known (not looked up)",
    "operator not found (what is outside not all known)",
    "a limit of the engine reached (not the program's)"};

static void print_unknowns(const MsfSemaResult *bound, const MsfNames *names, const MsfLexerResult *lexed,
                           const char *path, FILE *out) {
  __atomic_fetch_add(&unknown_files, 1, __ATOMIC_RELAXED);
  for (size_t k = 0; k < bound->nunknowns; k++) {
    const MsfSemaUnknown *u = &bound->unknowns[k];
    __atomic_fetch_add(&unknown_counts[u->why], 1, __ATOMIC_RELAXED);
    if (u->why == MSF_SEMA_UNKNOWN_OPEN) {
      __atomic_fetch_add(&unknown_files_open, 1, __ATOMIC_RELAXED);
      fprintf(out, "%s: unknown: %s\n", path, unknown_whys[u->why]);
      continue;
    }
    uint32_t len = 0;
    const uint8_t *text = u->name == MSF_SEMA_NO_NAME ? (const uint8_t *)"" : msf_names_text(names, u->name, &len);
    if (u->token == MSF_SEMA_NO_TOKEN || u->token >= lexed->ntoks) {
      fprintf(out, "%s: unknown: %s%s%.*s\n", path, unknown_whys[u->why], len ? ": " : "", (int)len, text);
      continue;
    }
    const MsfLexerToken *at = &lexed->toks[u->token];
    fprintf(out, "%s:%u:%u: unknown: %s: %.*s\n", path, at->line, at->col, unknown_whys[u->why],
            (int)len, text);
  }
}

/* The names' part of -pd (spec/swift/sema), as swiftc writes it: the records (-pr), the types
   (-pt), the unknowns (-pu), or the diagnostics. */
static void print_names(const MsfFile *file, FILE *out) {
  const MsfSemaResult *bound = file->bound;
  if (!bound)
    return;
  if (bound->too_deep)
    fprintf(out, "%s: not bound: nested more than %d levels deep\n", file->path, MSF_SEMA_MAX_DEPTH);
  size_t n = strlen(file->path); /* an interface is what a compiler made of a module: known to
                                    be good (and it declares a name twice for two platforms) */
  bool interface = n > 15 && strcmp(file->path + n - 15, ".swiftinterface") == 0;
  if (!file->bound_ok || interface)
    return;
  if (contract_mode)
    print_contract(&msf_sema_tables_swift, bound, file->lexed->toks, file->parsed, file->path, out);
  else if (types_mode)
    print_expr_types(bound, file->names, file->lexed, file->parsed, out);
  else if (unknowns_mode)
    print_unknowns(bound, file->names, file->lexed, file->path, out);
  else
    print_diagnostics(file, MSF_STAGE_BIND, out);
}

/* -pd: each file's diagnostics, `== path` then swiftc's form: the lexer's, the parser's, the
   names'; a file that does not parse has `PATH: does not parse`. */
static void *diag_list_visit(void *context, const MsfFile *file) {
  const Run *r = context;
  show_operators(file);
  Text *out = NULL;
  FILE *dest = stdout;
  if (!r->direct) {
    out = xcalloc(1, sizeof *out);
    text_open(out);
    dest = out->file;
  }
  fprintf(dest, "== %s\n", file->path);
  bool plain = !unknowns_mode && !types_mode && !contract_mode;
  if (plain) /* the lexer's, as the parse had it read */
    print_diagnostics(file, MSF_STAGE_LEX, dest);
  if (file->parsed_ok) {
    if (plain)
      print_diagnostics(file, MSF_STAGE_PARSE, dest);
    print_names(file, dest);
    if (getenv("LX_FILE_TIME")) /* each file's time, to stderr (`time MS PATH`) */
      fprintf(stderr, "time %ld %s\n", (long)(file->bind_seconds * 1000), file->path);
  } else {
    fprintf(dest, "%s: does not parse%s\n", file->path,
            file->parsed->too_deep ? " (nested too deep)" : "");
  }
  return out;
}

static int diag_list(const MsfParserTables *syntax, const char *list) {
  bool parse_only = getenv("LX_PARSE_ONLY") != NULL; /* the lexer's and the parser's only
                                                         (swiftc -parse's) */
  MsfSessionOptions options = options_for(syntax, parse_only ? MSF_STAGE_PARSE : MSF_STAGE_BIND);
  options.flags |= MSF_SESSION_DIAGNOSTICS;
  options.sdk = getenv("LX_SDK"); /* the names' diagnostics with what the files import */
  options.index = getenv("LX_INDEX");
  options.target = options.sdk || options.index ? given_target() : NULL; /* (an index alone: no SDK's) */
  options.sema_flags = (types_mode ? MSF_SEMA_EXPR_TYPES : 0) | (contract_mode ? MSF_SEMA_DECISIONS : 0);
  Run r = {session_of(&options), syntax, false, false};
  size_t nfiles = add_list(r.session, list);
  r.direct = options.jobs == 1 || nfiles <= 1;
  run(&r, diag_list_visit, put_text);
  if (unknowns_mode) {
    printf("-- unknowns: %zu files bound, %zu of them in an open world\n", unknown_files,
           unknown_files_open);
    for (int w = 1; w < MSF_SEMA_NUNKNOWNS; w++)
      printf("%10zu  %s\n", unknown_counts[w], unknown_whys[w]);
  }
  msf_session_free(r.session);
  return 0;
}

int main(int argc, char **argv) {
  if (argc == 5 && strcmp(argv[1], "-n") == 0 && strcmp(argv[3], "-l") == 0)
    return names_main(tables(argv[2]), argv[4]);
  if (argc == 5 && strcmp(argv[1], "-pl") == 0 && strcmp(argv[3], "-l") == 0)
    return tree_list(syntax_tables(argv[2]), argv[4]);
  if (argc == 5 && strcmp(argv[1], "-pd") == 0 && strcmp(argv[3], "-l") == 0)
    return diag_list(syntax_tables(argv[2]), argv[4]);
  if (argc == 5 && strcmp(argv[1], "-pu") == 0 && strcmp(argv[3], "-l") == 0) {
    unknowns_mode = true; /* -pd's walk, the unknowns instead of the diagnostics */
    return diag_list(syntax_tables(argv[2]), argv[4]);
  }
  if (argc == 5 && strcmp(argv[1], "-pr") == 0 && strcmp(argv[3], "-l") == 0) {
    contract_mode = true; /* -pd's walk, the result's records (contract.c) */
    return diag_list(syntax_tables(argv[2]), argv[4]);
  }
  if (argc == 5 && strcmp(argv[1], "-pt") == 0 && strcmp(argv[3], "-l") == 0) {
    types_mode = true; /* -pd's walk, each expression's type instead of the diagnostics */
    return diag_list(syntax_tables(argv[2]), argv[4]);
  }
  if (argc == 5 && strcmp(argv[1], "-nb") == 0 && strcmp(argv[3], "-l") == 0)
    return bind_list(syntax_tables(argv[2]), argv[4]);
  if (argc == 5 && strcmp(argv[1], "-pb") == 0 && strcmp(argv[3], "-l") == 0)
    return tree_bench(syntax_tables(argv[2]), argv[4]);
  if (argc == 5 && strcmp(argv[1], "-p") == 0 && strcmp(argv[3], "-e") == 0)
    return tree_main(syntax_tables(argv[2]), NULL, argv[4]);
  if (argc == 4 && strcmp(argv[1], "-p") == 0)
    return tree_main(syntax_tables(argv[2]), argv[3], NULL);
  bool all = false;
  int i = 1;
  if (argc == 3 && strcmp(argv[1], "-m") == 0) {
    const MsfLexerTables *t = tables(argv[2]);
    for (uint32_t k = 0; k < t->ndiags; k++)
      printf("%s: %s\n", t->diags[k].warning ? "warning" : "error", t->diags[k].msg);
    return 0;
  }
  if (argc >= 4 && strcmp(argv[1], "-c") == 0)
    return argc == 5 && strcmp(argv[3], "-l") == 0 ? canon_main(tables(argv[2]), argv[4], NULL)
                                                   : canon_main(tables(argv[2]), NULL, argv[3]);
  if (argc == 3 && strcmp(argv[1], "-s") == 0) {
    Spec *s;
    const MsfLexerTables *t = lxc_load(argv[2], &s);
    lxc_report(s, t, stdout);
    return 0;
  }
  if (argc == 5 && strcmp(argv[1], "-b") == 0 && strcmp(argv[3], "-l") == 0)
    return bench(tables(argv[2]), argv[4]);
  if (i < argc && strcmp(argv[i], "-a") == 0)
    all = true, i++;
  if (argc - i < 2)
    die("usage: msfdump [-a] (SPEC.lx | --swift) (FILE | -e TEXT) | msfdump -b TABLES -l LIST | "
        "msfdump -s SPEC.lx");
  const MsfLexerTables *t = tables(argv[i++]);
  size_t len;
  char *src;
  if (strcmp(argv[i], "-e") == 0) {
    if (i + 1 >= argc)
      die("-e takes the text");
    src = argv[i + 1];
    len = strlen(src);
  } else {
    src = read_file(argv[i], &len);
  }
  const uint8_t *u = (const uint8_t *)src;
  MsfLexerResult r;
  uint32_t hints[64];
  size_t nhints = 0;
  for (const char *h = getenv("LX_HINTS"); h && *h && nhints < 64;) { /* LX_HINTS=8,11 */
    hints[nhints++] = (uint32_t)strtoul(h, (char **)&h, 10);
    if (*h == ',')
      h++;
  }
  /* msf_lexer_run_hinted wants them ascending: sorted, a repeat dropped */
  for (size_t i = 1; i < nhints; i++)
    for (size_t k = i; k > 0 && hints[k - 1] > hints[k]; k--) {
      uint32_t x = hints[k];
      hints[k] = hints[k - 1];
      hints[k - 1] = x;
    }
  size_t unique = 0;
  for (size_t i = 0; i < nhints; i++)
    if (!unique || hints[unique - 1] != hints[i])
      hints[unique++] = hints[i];
  nhints = unique;
  msf_lexer_run_hinted(t, u, (uint32_t)len, hints, nhints, &r);
  if (!all)
    msf_lexer_significant(t, u, &r);
  for (size_t k = 0; k < r.ntoks; k++) {
    const MsfLexerToken *x = &r.toks[k];
    char kn[96], an[64];
    kind_name(t, x, kn, sizeof kn);
    aux_name(t, x, an, sizeof an);
    printf("%4zu %4u:%-4u pos=%-5u len=%-4u ", k, x->line, x->col, x->pos, x->len);
    if (!all)
      printf("nl=%d ", x->nl);
    printf("%-30s %-18s ", kn, an);
    print_text(u, x->pos, x->len);
    putchar('\n');
  }
  for (size_t k = 0; k < r.ndiags; k++) {
    const MsfLexerDiag *d = &r.diags[k];
    uint32_t line, col;
    msf_lexer_locate(&r, d->pos, &line, &col);
    if (d->diag < 0) {
      printf("diag %u:%u pos=%u internal: no rule matched\n", line, col, d->pos);
      continue;
    }
    char msg[256];
    msf_lexer_diag_message(t, d, msg, sizeof msg);
    printf("diag %u:%u pos=%u %s %s: %s\n", line, col, d->pos,
           t->diags[d->diag].warning ? "warning" : "error", t->diags[d->diag].name, msg);
  }
  if (r.internal_error)
    printf("internal error: the engine stopped (%s)\n", stop_reason(r.internal_error));
  printf("-- %zu bytes, valid UTF-8: %s, plain runs skipped %llu bytes\n", len,
         r.valid_utf8 ? "yes" : "no", (unsigned long long)r.fast_bytes);
  if (r.hints_unmet)
    printf("-- hints swallowed: %u (a mark cut a token, then no token started there)\n",
           r.hints_unmet);
  msf_lexer_free(&r);
  return 0;
}
