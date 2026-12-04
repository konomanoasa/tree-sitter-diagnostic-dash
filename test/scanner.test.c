#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>

static size_t allocations, fail_at;

static void *test_realloc(void *pointer, size_t size) {
  return ++allocations == fail_at ? NULL : realloc(pointer, size);
}

#ifdef TREE_SITTER_REUSE_ALLOCATOR
void *(*ts_current_malloc)(size_t) = malloc;
void *(*ts_current_calloc)(size_t, size_t) = calloc;
void *(*ts_current_realloc)(void *, size_t) = test_realloc;
void (*ts_current_free)(void *) = free;
#else
#define ts_realloc test_realloc
#endif
#include "../src/scanner.c"

struct Mock {
  TSLexer lexer;
  const char *next;
  const char *mark;
};

static void step(TSLexer *lexer, bool skip) {
  (void)skip;
  struct Mock *mock = (struct Mock *)lexer;
  if (*mock->next) mock->next++;
  lexer->lookahead = (unsigned char)*mock->next;
}
static void mark(TSLexer *lexer) {
  struct Mock *mock = (struct Mock *)lexer;
  mock->mark = mock->next;
}
static bool eof(const TSLexer *lexer) {
  return !*((const struct Mock *)lexer)->next;
}
static struct Mock input(const char *source) {
  return (struct Mock){
    .lexer =
      {.lookahead = (unsigned char)*source,
        .advance = step,
        .mark_end = mark,
        .eof = eof},
    .next = source,
    .mark = source,
  };
}

static bool begin(struct Scanner *scanner, struct Mock *mock) {
  const bool valid[TOKEN_TYPE_COUNT] = {[START] = true};
  return tree_sitter_diagnostic_dash_external_scanner_scan(
    scanner,
    &mock->lexer,
    valid
  );
}

static void
allocation_failure_discards_partial_events_and_allows_fresh_parse(void) {
  const char *source =
    ": <<'a\na\nb'\na\na\na\nb\n"
    ") echo if <<Q\n) body\nQ\n"
    "${}() : >; f() { cat <<$(tag) <<B\n${v:-$(echo x)}\n$(tag)\n"
    "`(echo x) \"`\nB\n}; if a; then b;";
  struct Scanner *scanner =
    tree_sitter_diagnostic_dash_external_scanner_create();
  struct Mock mock = input(source);
  assert(scanner && begin(scanner, &mock));
  size_t attempts = allocations;
  tree_sitter_diagnostic_dash_external_scanner_destroy(scanner);

  for (size_t i = 1; i <= attempts; i++) {
    scanner = tree_sitter_diagnostic_dash_external_scanner_create();
    mock = input(source);
    allocations = 0;
    fail_at = i;
    assert(!begin(scanner, &mock));
    assert(scanner->count == 0 && scanner->cursor == 0);
    fail_at = 0;
    mock = input(source);
    assert(begin(scanner, &mock));
    assert(scanner->events[scanner->count - 1].symbol == FINISH);
    tree_sitter_diagnostic_dash_external_scanner_destroy(scanner);
  }
}

static void restored_cursor_emits_the_same_zero_width_fault(void) {
  const char *source = ": 'x";
  struct Mock mock = input(source);
  struct Scanner *scanner =
    tree_sitter_diagnostic_dash_external_scanner_create();
  assert(scanner && begin(scanner, &mock));
  const enum TokenType prefix[] =
    {SOURCE, BEGIN_WORD, BEGIN_SINGLE_QUOTED, SOURCE};
  mock = input(source);
  for (size_t i = 0; i < sizeof(prefix) / sizeof(prefix[0]); i++) {
    bool valid[TOKEN_TYPE_COUNT] = {false};
    valid[prefix[i]] = true;
    assert(tree_sitter_diagnostic_dash_external_scanner_scan(
      scanner,
      &mock.lexer,
      valid
    ));
    assert(mock.lexer.result_symbol == prefix[i]);
  }
  char buffer[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  unsigned length =
    tree_sitter_diagnostic_dash_external_scanner_serialize(scanner, buffer);
  assert(length > 0 && length <= sizeof(buffer));
  const bool valid[TOKEN_TYPE_COUNT] = {[SINGLE_QUOTE_GAP] = true};
  for (unsigned i = 0; i < 2; i++) {
    assert(tree_sitter_diagnostic_dash_external_scanner_scan(
      scanner,
      &mock.lexer,
      valid
    ));
    assert(
      mock.lexer.result_symbol == SINGLE_QUOTE_GAP && mock.mark == source + 4
    );
    tree_sitter_diagnostic_dash_external_scanner_deserialize(
      scanner,
      buffer,
      length
    );
  }
  tree_sitter_diagnostic_dash_external_scanner_destroy(scanner);
}

static void nesting_limit_interrupts_without_a_syntax_fault(void) {
  char source[NESTING_LIMIT * 3 + 4];
  for (size_t depth = NESTING_LIMIT; depth <= NESTING_LIMIT + 1; depth++) {
    size_t n = 0;
    for (size_t i = 0; i < depth; i++) {
      source[n++] = '$';
      source[n++] = '(';
    }
    for (size_t i = 0; i < depth; i++) source[n++] = ')';
    source[n] = '\0';
    struct Scanner *scanner =
      tree_sitter_diagnostic_dash_external_scanner_create();
    struct Mock mock = input(source);
    assert(scanner && begin(scanner, &mock) == (depth == NESTING_LIMIT));
    if (depth == NESTING_LIMIT) {
      assert(
        scanner->count == 2 &&
        scanner->events[0].symbol == SOURCE &&
        scanner->events[1].symbol == FINISH
      );
    } else assert(scanner->count == 0);
    tree_sitter_diagnostic_dash_external_scanner_destroy(scanner);
  }
}

static void
fresh_scan_after_a_different_document_replays_the_same_events(void) {
  const char *source = "cat <<E\n${v:-\nE\nif :; then fi\n: >";
  struct Scanner *scanner =
    tree_sitter_diagnostic_dash_external_scanner_create();
  struct Mock mock = input(source);
  assert(scanner && begin(scanner, &mock));
  size_t count = scanner->count;
  struct Event *events = malloc(count * sizeof(*events));
  assert(events);
  memcpy(events, scanner->events, count * sizeof(*events));
  mock = input(": `cat <<A <<B)unused\nA\n$(arg | next)\nB\n`");
  assert(begin(scanner, &mock));
  mock = input(source);
  assert(begin(scanner, &mock) && scanner->count == count);
  for (size_t i = 0; i < count; i++) {
    assert(scanner->events[i].symbol == events[i].symbol);
    assert(scanner->events[i].length == events[i].length);
  }
  free(events);
  tree_sitter_diagnostic_dash_external_scanner_destroy(scanner);
}

int main(void) {
  allocation_failure_discards_partial_events_and_allows_fresh_parse();
  restored_cursor_emits_the_same_zero_width_fault();
  nesting_limit_interrupts_without_a_syntax_fault();
  fresh_scan_after_a_different_document_replays_the_same_events();
  return 0;
}
