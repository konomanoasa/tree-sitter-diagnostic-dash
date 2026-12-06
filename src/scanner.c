#include "tree_sitter/alloc.h"
#include "tree_sitter/parser.h"
#include <stdint.h>
#include <string.h>

#include "tokens.h"

enum Stage {
  CONDITION,
  CONSEQUENCE,
  ALTERNATIVE,
  FOR_NAME,
  FOR_IN,
  FOR_WORDS,
  FOR_DO,
  CASE_WORD,
  CASE_IN,
  CASE_ITEM,
  CASE_PATTERN,
  CASE_END_PATTERN,
  CASE_BODY,
  FUNCTION_PAREN,
  FUNCTION_BODY,
  AFTER_PIPE,
  AFTER_AND,
  AFTER_BANG,
  RUNNING
};
struct Token;

struct Frame {
  enum TokenType kind;
  size_t start;
  enum Stage stage;
  size_t opening;
};

struct Event {
  enum TokenType symbol;
  size_t length;
};

struct Scanner {
  struct Event *events;
  size_t count, capacity, cursor;
};

struct Plan {
  struct Scanner *scanner;
  struct Frame *frames;
  size_t depth, capacity, published, position;
  unsigned nesting;
  bool failed, muted;
  struct Token *held;
};

static void *reserve(void *data, size_t *capacity, size_t count, size_t width) {
  if (count <= *capacity) return data;
  if (count > SIZE_MAX / width) return NULL;
  size_t next = *capacity ? *capacity : 16;
  if (next < count) next = next > SIZE_MAX / width / 2 ? count : next * 2;
  if (next < count) next = count;
  void *result = ts_realloc(data, next * width);
  if (result) *capacity = next;
  return result;
}

static void emit(struct Plan *plan, enum TokenType symbol, size_t end) {
  if (end < plan->position) plan->failed = true;
  if (plan->failed) return;
  struct Scanner *s = plan->scanner;
  struct Event *events =
    reserve(s->events, &s->capacity, s->count + 1, sizeof(*events));
  if (!events) {
    plan->failed = true;
    return;
  }
  s->events = events;
  events[s->count++] = (struct Event){symbol, end - plan->position};
  plan->position = end;
}

static void source_to(struct Plan *plan, size_t end) {
  if (plan->position < end) emit(plan, SOURCE, end);
}

static bool begin_stage(
  struct Plan *plan,
  enum TokenType kind,
  size_t start,
  enum Stage stage
) {
  if (plan->failed) return false;
  struct Frame *frames =
    reserve(plan->frames, &plan->capacity, plan->depth + 1, sizeof(*frames));
  if (!frames) {
    plan->failed = true;
    return false;
  }
  plan->frames = frames;
  frames[plan->depth++] =
    (struct Frame){.kind = kind, .start = start, .stage = stage};
  return true;
}

static bool open_owner(struct Plan *plan, enum TokenType kind, size_t start) {
  return begin_stage(plan, kind, start, CONDITION);
}

static void close_owner(struct Plan *plan, size_t end) {
  if (plan->published == plan->depth) {
    source_to(plan, end);
    emit(plan, END_OWNER, end);
    plan->published--;
  }
  plan->depth--;
}

static void publish_owners(struct Plan *plan) {
  while (plan->published < plan->depth) {
    struct Frame *frame = &plan->frames[plan->published++];
    source_to(plan, frame->start);
    emit(plan, frame->kind, frame->start);
    frame->opening = plan->scanner->count;
  }
}

struct Fault {
  enum TokenType kind;
  size_t start, end;
};

static void report(
  struct Plan *plan,
  struct Fault fault,
  size_t boundary,
  enum TokenType recovery
) {
  if (plan->muted) return;
  publish_owners(plan);
  source_to(plan, fault.start);
  emit(plan, fault.kind, fault.end);
  if (fault.end < boundary) emit(plan, RECOVERY_FRAGMENT, boundary);
  emit(plan, recovery, boundary);
}

enum { END_INPUT = -2 };

struct Unit {
  int32_t character;
  size_t position;
};
struct Text {
  struct Unit *units;
  size_t count, capacity;
};
struct HereBound;
struct Input {
  const struct Unit *units;
  size_t index, count, end;
  enum TokenType boundary;
  struct HereBound *here;
};

static bool append_unit(struct Text *text, struct Unit unit) {
  struct Unit *units =
    reserve(text->units, &text->capacity, text->count + 1, sizeof(*units));
  if (!units) return false;
  text->units = units;
  units[text->count++] = unit;
  return true;
}

static int32_t peek(struct Input in) {
  return in.index < in.count ? in.units[in.index].character : END_INPUT;
}
static size_t offset(struct Input in) {
  return in.index < in.count ? in.units[in.index].position : in.end;
}
static size_t consumed_end(struct Input in) {
  return in.units[in.index - 1].position + 1;
}
static size_t lexeme_end(struct Input in, size_t beginning) {
  while (
    in.index - beginning >= 2 &&
    in.units[in.index - 1].character == '\n' &&
    in.units[in.index - 2].character == '\\'
  )
    in.index -= 2;
  return in.index > beginning ? consumed_end(in) : offset(in);
}
static int32_t take(struct Input *in) {
  return in->index < in->count ? in->units[in->index++].character : END_INPUT;
}
static void skip_line(struct Input *in) {
  while (peek(*in) != END_INPUT && peek(*in) != '\n') take(in);
}
static bool accept(struct Input *in, int32_t c) {
  if (peek(*in) != c) return false;
  in->index++;
  return true;
}
static void skip_continuations(struct Input *in) {
  while (
    peek(*in) == '\\' &&
    in->index + 1 < in->count &&
    in->units[in->index + 1].character == '\n'
  )
    in->index += 2;
}
static int32_t logical_take(struct Input *in) {
  int32_t c = take(in);
  skip_continuations(in);
  return c;
}
enum Result { OK, TRUNCATED, UNHANDLED };

static enum Result
missing(struct Plan *plan, struct Input in, enum TokenType fault) {
  size_t at = offset(in);
  report(plan, (struct Fault){fault, at, at}, at, in.boundary);
  return TRUNCATED;
}

static bool one_of(int32_t c, const char *set) {
  return c > 0 && c < 128 && strchr(set, (int)c) != NULL;
}

static bool delimiter(int32_t c) {
  return c == END_INPUT || one_of(c, " \t\n;&|()<>");
}

static bool letter(int32_t c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
static bool digit(int32_t c) {
  return c >= '0' && c <= '9';
}

static bool parameter_name(struct Input *in, bool braced) {
  int32_t c = peek(*in);
  if (letter(c)) {
    do logical_take(in);
    while (letter(peek(*in)) || digit(peek(*in)));
  } else if (digit(c)) {
    do logical_take(in);
    while (braced && digit(peek(*in)));
  } else if (one_of(c, "@*#?$!-")) {
    logical_take(in);
  } else {
    return false;
  }
  return true;
}

enum ListPosition { EMPTY, SIMPLE, COMPOUND, REDIRECTED_COMPOUND, SEPARATED };
enum Lexeme {
  END,
  WORD,
  IF,
  THEN,
  ELIF,
  ELSE,
  FI,
  FOR,
  IN,
  WHILE,
  UNTIL,
  DO,
  DONE,
  CASE,
  ESAC,
  LBRACE,
  RBRACE,
  BANG,
  NEWLINE,
  SEMI,
  AMP,
  PIPE,
  AND,
  OR,
  LEFT,
  RIGHT,
  DOUBLE_SEMI,
  REDIRECT,
  LEXEME_COUNT
};
enum Redirect { FILE_REDIRECT, HERE, HERE_TABS };
struct Token {
  enum Lexeme kind;
  size_t start, end, opening;
  bool assignment, name, function_name, carried;
  enum Redirect redirect;
};
static enum Lexeme keyword(const char *text) {
  static const struct {
    const char *text;
    enum Lexeme kind;
  } words[] = {
    {"if", IF},
    {"then", THEN},
    {"elif", ELIF},
    {"else", ELSE},
    {"fi", FI},
    {"for", FOR},
    {"in", IN},
    {"while", WHILE},
    {"until", UNTIL},
    {"do", DO},
    {"done", DONE},
    {"case", CASE},
    {"esac", ESAC},
    {"{", LBRACE},
    {"}", RBRACE},
    {"!", BANG}
  };
  for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
    if (strcmp(text, words[i].text) == 0) return words[i].kind;
  return WORD;
}

static bool word_token(enum Lexeme k) {
  return k >= WORD && k <= BANG;
}

static bool allowed_function(const char *word) {
  static const char *const special[] = {
    "break",
    "continue",
    "eval",
    "exec",
    "exit",
    "export",
    "local",
    "readonly",
    "return",
    "set",
    "shift",
    "times",
    "trap",
    "unset"
  };
  for (size_t i = 0; i < sizeof(special) / sizeof(*special); i++)
    if (strcmp(special[i], word) == 0) return false;
  return true;
}

struct List {
  size_t base;
  enum ListPosition position;
  struct Token candidate;
  bool standalone;
  size_t end;
};

static struct Frame *current(struct Plan *plan, size_t base) {
  return plan->depth > base ? &plan->frames[plan->depth - 1] : NULL;
}
static bool begin_function(struct Plan *plan, struct Token name) {
  if (!begin_stage(plan, BEGIN_FUNCTION_DEFINITION, name.start, FUNCTION_PAREN))
    return false;
  if (plan->muted || !name.opening) return true;

  struct Scanner *scanner = plan->scanner;
  size_t index = name.opening - 1, count = scanner->count;
  emit(plan, BEGIN_FUNCTION_DEFINITION, plan->position);
  if (plan->failed) return false;
  struct Event *events = scanner->events;
  memmove(
    events + index + 1,
    events + index,
    (count - index) * sizeof(*events)
  );
  events[index] = (struct Event){BEGIN_FUNCTION_DEFINITION, 0};
  plan->frames[plan->published++].opening = name.opening;
  return true;
}

static void finish_wrappers(struct Plan *plan, size_t base, size_t end) {
  struct Frame *f;
  while ((f = current(plan, base)) && f->stage == RUNNING)
    close_owner(plan, end);
}
static bool is_compound(enum ListPosition pos) {
  return pos == COMPOUND || pos == REDIRECTED_COMPOUND;
}
static bool is_command(enum ListPosition pos) {
  return pos == SIMPLE || is_compound(pos);
}

static enum TokenType expected(const struct Frame *f, enum ListPosition pos) {
  if (!f) return UNEXPECTED_TOKEN;
  switch (f->stage) {
    case FOR_NAME:
      return NAME_GAP;
    case FOR_IN:
    case FOR_WORDS:
    case FOR_DO:
      return DO_GAP;
    case CASE_WORD:
      return CASE_WORD_GAP;
    case CASE_IN:
      return IN_GAP;
    case CASE_ITEM:
    case CASE_BODY:
      return ESAC_GAP;
    case CASE_PATTERN:
      return PATTERN_GAP;
    case CASE_END_PATTERN:
      return PATTERN_ENDING_GAP;
    case FUNCTION_PAREN:
      return FUNCTION_PARENTHESIS_GAP;
    case FUNCTION_BODY:
    case AFTER_AND:
    case AFTER_PIPE:
    case AFTER_BANG:
      return COMMAND_GAP;
    default:
      break;
  }
  if (pos == EMPTY) return COMMAND_GAP;
  switch (f->kind) {
    case BEGIN_IF_CLAUSE:
      return f->stage == CONDITION ? THEN_GAP : FI_GAP;
    case BEGIN_BRACE_GROUP:
      return GROUP_ENDING_GAP;
    case BEGIN_SUBSHELL:
      return SUBSHELL_ENDING_GAP;
    default:
      return f->stage == CONDITION ? DO_GAP : DONE_GAP;
  }
}

static const struct {
  enum TokenType owner;
  enum Stage stage;
} command_openings[LEXEME_COUNT] = {
  [IF] = {BEGIN_IF_CLAUSE, CONDITION},
  [FOR] = {BEGIN_FOR_CLAUSE, FOR_NAME},
  [WHILE] = {BEGIN_WHILE_CLAUSE, CONDITION},
  [UNTIL] = {BEGIN_UNTIL_CLAUSE, CONDITION},
  [CASE] = {BEGIN_CASE_CLAUSE, CASE_WORD},
  [LBRACE] = {BEGIN_BRACE_GROUP, CONDITION},
  [LEFT] = {BEGIN_SUBSHELL, CONDITION},
  [BANG] = {BEGIN_COMMAND_CONTINUATION, AFTER_BANG},
};

static bool start_compound(struct Plan *plan, struct Token t) {
  enum TokenType owner = command_openings[t.kind].owner;
  return owner &&
    begin_stage(plan, owner, t.start, command_openings[t.kind].stage);
}

enum Header { LIST_TOKEN, CONSUMED, BAD_HEADER };
static enum Header header(struct Frame *f, struct Token t, struct List *list) {
  enum Lexeme k = t.kind;
  switch (f->stage) {
    case FOR_NAME:
      if (!word_token(k) || !t.name) return BAD_HEADER;
      f->stage = FOR_IN;
      break;
    case FOR_IN:
      if (k == IN) {
        f->stage = FOR_WORDS;
        break;
      }
      if (k == SEMI) {
        f->stage = FOR_DO;
        break;
      }
      if (k == NEWLINE) return LIST_TOKEN;
      if (k != DO) return BAD_HEADER;
      f->stage = CONSEQUENCE;
      break;
    case FOR_WORDS:
      if (word_token(k)) break;
      if (k != SEMI && k != NEWLINE) return BAD_HEADER;
      f->stage = FOR_DO;
      break;
    case FOR_DO:
      if (k == NEWLINE) return LIST_TOKEN;
      if (k != DO) return BAD_HEADER;
      f->stage = CONSEQUENCE;
      break;
    case CASE_WORD:
      if (!word_token(k)) return BAD_HEADER;
      f->stage = CASE_IN;
      break;
    case CASE_IN:
      if (k == NEWLINE) return LIST_TOKEN;
      if (k != IN) return BAD_HEADER;
      f->stage = CASE_ITEM;
      break;
    case CASE_ITEM:
      if (k == ESAC || k == NEWLINE) return LIST_TOKEN;
      if (k == LEFT) {
        f->stage = CASE_PATTERN;
        break;
      }
      if (!word_token(k)) return BAD_HEADER;
      f->stage = CASE_END_PATTERN;
      break;
    case CASE_PATTERN:
      if (!word_token(k)) return BAD_HEADER;
      f->stage = CASE_END_PATTERN;
      break;
    case CASE_END_PATTERN:
      if (k == PIPE) f->stage = CASE_PATTERN;
      else if (k == RIGHT) f->stage = CASE_BODY;
      else return BAD_HEADER;
      break;
    case FUNCTION_PAREN:
      if (k != RIGHT) return BAD_HEADER;
      f->stage = FUNCTION_BODY;
      break;
    case FUNCTION_BODY:
    case AFTER_PIPE:
    case AFTER_AND:
    case AFTER_BANG:
      if (k == NEWLINE && f->stage != AFTER_BANG) return LIST_TOKEN;
      if (k == BANG && f->stage != AFTER_AND) return BAD_HEADER;
      if (k != WORD && k != REDIRECT && !command_openings[k].owner)
        return BAD_HEADER;
      f->stage = RUNNING;
      return LIST_TOKEN;
    default:
      return LIST_TOKEN;
  }
  list->position = EMPTY;
  return CONSUMED;
}

static bool clause_delimiter(
  const struct Frame *f,
  enum Lexeme k,
  enum ListPosition position
) {
  if (k == RIGHT) return f->kind == BEGIN_SUBSHELL;
  if (k == DOUBLE_SEMI) return f->stage == CASE_BODY;
  if (position == SIMPLE) return false;
  if (position == REDIRECTED_COMPOUND && f->kind != BEGIN_CASE_CLAUSE)
    return false;
  switch (f->kind) {
    case BEGIN_CASE_CLAUSE:
      return k == ESAC && (f->stage == CASE_ITEM || f->stage == CASE_BODY);
    case BEGIN_BRACE_GROUP:
      return k == RBRACE;
    case BEGIN_IF_CLAUSE:
      if (f->stage == CONDITION) return k == THEN;
      return k == FI || (f->stage == CONSEQUENCE && (k == ELIF || k == ELSE));
    case BEGIN_WHILE_CLAUSE:
    case BEGIN_UNTIL_CLAUSE:
    case BEGIN_FOR_CLAUSE:
      return f->stage == CONDITION ? k == DO
                                   : f->stage == CONSEQUENCE && k == DONE;
    default:
      return false;
  }
}

static void advance_clause(
  struct Plan *plan,
  struct Frame *f,
  struct Token t,
  struct List *list
) {
  switch (t.kind) {
    case THEN:
    case DO:
      f->stage = CONSEQUENCE;
      break;
    case ELIF:
      f->stage = CONDITION;
      break;
    case ELSE:
      f->stage = ALTERNATIVE;
      break;
    case DOUBLE_SEMI:
      f->stage = CASE_ITEM;
      break;
    default:
      close_owner(plan, t.end);
      list->position = COMPOUND;
      list->end = t.end;
      list->standalone = false;
      return;
  }
  list->position = EMPTY;
}

static bool legacy_stop(enum Lexeme k) {
  return k == RIGHT ||
    k == DOUBLE_SEMI ||
    k == THEN ||
    k == ELIF ||
    k == ELSE ||
    k == FI ||
    k == DO ||
    k == DONE ||
    k == ESAC ||
    k == RBRACE;
}

static bool
substitution_end(enum TokenType scope, enum Lexeme k, const struct List *list) {
  if (scope != BEGIN_BACKQUOTE_SUBSTITUTION)
    return scope == BEGIN_COMMAND_SUBSTITUTION && k == RIGHT;
  if (k == LEFT)
    return is_compound(list->position) ||
      (list->position == SIMPLE && !list->standalone);
  if (word_token(k) && list->position == SIMPLE) return false;
  return legacy_stop(k) || (is_compound(list->position) && word_token(k));
}

struct Document {
  uint8_t *bytes;
  size_t length, capacity;
  bool quoted, tabs;
};

static size_t utf8(uint32_t c, uint8_t bytes[4]) {
  if (c < 0x80) {
    bytes[0] = (uint8_t)c;
    return 1;
  }
  size_t n = c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
  for (size_t i = n - 1; i; i--) {
    bytes[i] = (uint8_t)(0x80 | (c & 63));
    c >>= 6;
  }
  bytes[0] = (uint8_t)((n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0) | c);
  return n;
}

static bool put_bytes(struct Document *doc, const uint8_t *bytes, size_t n) {
  if (!n) return true;
  if (n > SIZE_MAX - doc->length) return false;
  uint8_t *data = reserve(doc->bytes, &doc->capacity, doc->length + n, 1);
  if (!data) return false;
  doc->bytes = data;
  memcpy(data + doc->length, bytes, n);
  doc->length += n;
  return true;
}
static bool put_char(struct Document *doc, int32_t c) {
  uint8_t bytes[4];
  size_t n = utf8((uint32_t)c, bytes);
  return put_bytes(doc, bytes, n);
}
static unsigned hex_value(int32_t c) {
  if (digit(c)) return (unsigned)(c - '0');
  if (c >= 'a' && c <= 'f') return (unsigned)(c - 'a' + 10);
  if (c >= 'A' && c <= 'F') return (unsigned)(c - 'A' + 10);
  return 16;
}

static int32_t control_operand(struct Input *in) {
  int32_t c = take(in);
  if (c == '\\') accept(in, '\\');
  return c;
}

static bool quoted_escape(struct Document *doc, struct Input *in) {
  int32_t c = take(in);
  if (c == END_INPUT) return true;
  if (one_of(c, "xuU") || (c >= '0' && c <= '7')) {
    bool octal = digit(c);
    unsigned radix = octal ? 8 : 16;
    unsigned remaining = octal || c == 'x' ? 2 : c == 'u' ? 4 : 8;
    uint32_t value = octal ? (uint32_t)(c - '0') : 0;
    while (remaining-- && hex_value(peek(*in)) < radix)
      value = value * radix + hex_value(take(in));
    if (!octal && c != 'x')
      return value > 0x10ffff || put_char(doc, (int32_t)value);
    uint8_t byte = (uint8_t)value;
    return put_bytes(doc, &byte, 1);
  }
  if (c == 'c') {
    c = control_operand(in);
    if (c == END_INPUT) return true;
    uint8_t bytes[4];
    size_t n = utf8((uint32_t)c, bytes);
    bytes[0] = bytes[0] < 0x40 ? bytes[0] + 0x40 : bytes[0] & 0x1f;
    return put_bytes(doc, bytes, n);
  }
  static const char escapes[] = "abefnrtv\\\"'";
  static const char values[] = "\a\b\033\f\n\r\t\v\\\"'";
  const char *found = c > 0 && c < 128 ? strchr(escapes, (int)c) : NULL;
  return found ? put_char(doc, values[found - escapes])
               : put_char(doc, '\\') && put_char(doc, c);
}

enum DelimMode { PLAIN, DOUBLE, PARAM_DOUBLE, MATH };
enum DelimGroup { PARAM, CMD, BACK, ARITH, PAREN, INNER_QUOTE };
struct DelimFrame {
  enum DelimGroup kind;
  enum DelimMode saved;
  bool keeps_slash;
  size_t substitution_depth;
};

struct DelimStack {
  struct DelimFrame *frames;
  size_t depth, capacity;
};

static bool parameter_group(enum DelimGroup kind) {
  return kind == PARAM || kind == INNER_QUOTE;
}

static struct DelimFrame *push_delimiter(
  struct DelimStack *stack,
  enum DelimGroup kind,
  enum DelimMode mode
) {
  struct DelimFrame *frames =
    reserve(stack->frames, &stack->capacity, stack->depth + 1, sizeof(*frames));
  if (!frames) return NULL;
  stack->frames = frames;
  const struct DelimFrame *parent =
    stack->depth ? &frames[stack->depth - 1] : NULL;
  struct DelimFrame frame = {.kind = kind, .saved = mode};
  if (kind == CMD || kind == BACK) {
    frame.keeps_slash = true;
    frame.substitution_depth = stack->depth + 1;
  } else if (parent) {
    frame.keeps_slash = parent->keeps_slash;
    // Inside an operand's explicit quotes, parameters must close before the enclosing substitution.
    bool quoted_operand = mode == DOUBLE && parameter_group(parent->kind);
    if (parameter_group(kind) && !quoted_operand)
      frame.substitution_depth = parent->substitution_depth;
  }
  frames[stack->depth] = frame;
  return &frames[stack->depth++];
}

static enum DelimMode pop_delimiter(struct DelimStack *stack, size_t depth) {
  stack->depth = depth - 1;
  return stack->frames[stack->depth].saved;
}

static bool
append_name_spelling(struct Document *doc, struct Input *in, size_t end) {
  while (in->index < end)
    if (!put_char(doc, logical_take(in))) return false;
  return true;
}

static bool delimiter_parameter(
  struct Input *in,
  struct Document *doc,
  struct DelimFrame *frame,
  enum DelimMode *mode
) {
  int32_t c = peek(*in);
  if (c == '}' || c == END_INPUT) return true;
  if (c == '#') {
    if (!put_char(doc, logical_take(in))) return false;
    c = peek(*in);
    if (c == '}' || c == END_INPUT) return true;
    logical_take(in);
    if (c < 128 && peek(*in) == '}')
      return (!letter(c) && !digit(c) && !one_of(c, "@*#?$!-")) ||
        put_char(doc, c);
  } else {
    struct Input name = *in;
    if (!parameter_name(&name, true)) {
      uint8_t bytes[4];
      size_t n = utf8((uint32_t)take(in), bytes);
      return put_bytes(doc, bytes + 1, n - 1);
    }
    if (!append_name_spelling(doc, in, name.index)) return false;
    c = peek(*in);
    if (c == END_INPUT || c == '}') return true;
    logical_take(in);
  }
  if (c == '#' || c == '%') {
    if (*mode == PARAM_DOUBLE) {
      frame->keeps_slash = false;
      frame->substitution_depth = 0;
    }
    *mode = PLAIN;
  } else if (c == ':') {
    if (!put_char(doc, c)) return false;
    c = logical_take(in);
    if (c == END_INPUT) return true;
  }
  return put_char(doc, c);
}

static bool append_delimiter_escape(
  struct Document *doc,
  struct Input *in,
  enum DelimMode mode,
  const struct DelimFrame *top
) {
  int32_t next = peek(*in);
  if (next == END_INPUT) return put_char(doc, '\\');
  doc->quoted = true;
  bool keep = mode != PLAIN || (top && top->keeps_slash);
  bool parameter_brace = next == '}' && top && parameter_group(top->kind);
  if (keep && !parameter_brace && !one_of(next, "\\$`\"")) {
    if (!put_char(doc, '\\')) return false;
    if (mode == DOUBLE || mode == PARAM_DOUBLE) return true;
  }
  return put_char(doc, take(in));
}

static bool append_delimiter_quoted_text(
  struct Document *doc,
  struct Input *in,
  bool dollar_quote
) {
  size_t limit = SIZE_MAX;
  while (peek(*in) != END_INPUT && peek(*in) != '\'') {
    size_t before = doc->length;
    if (dollar_quote && accept(in, '\\')) {
      if (!quoted_escape(doc, in)) return false;
      for (size_t i = before; i < doc->length && limit == SIZE_MAX; i++)
        if (doc->bytes[i] == 0) limit = i;
    } else if (!put_char(doc, take(in))) return false;
    if (limit != SIZE_MAX) doc->length = limit;
  }
  return true;
}

static enum Result
read_delimiter(struct Plan *plan, struct Input *in, struct Document *doc) {
  enum DelimMode mode = PLAIN;
  struct DelimStack stack = {0};
  bool incomplete = false;
  for (;;) {
    skip_continuations(in);
    int32_t c = peek(*in);
    if (c == END_INPUT || (!stack.depth && mode == PLAIN && delimiter(c)))
      break;
    take(in);
    if (c == '$' || (mode == MATH && c == ')')) skip_continuations(in);
    const struct DelimFrame *top =
      stack.depth ? &stack.frames[stack.depth - 1] : NULL;
    if (c == '`' || (c == ')' && mode == PLAIN)) {
      size_t nearest = top ? top->substitution_depth : 0;
      if (
        nearest && stack.frames[nearest - 1].kind == (c == '`' ? BACK : CMD)
      ) {
        mode = pop_delimiter(&stack, nearest);
        if (!put_char(doc, c)) goto failed;
        continue;
      }
    }
    if (c == '\\') {
      if (!append_delimiter_escape(doc, in, mode, top)) goto failed;
      continue;
    }
    bool dollar_quote = mode == PLAIN && c == '$' && peek(*in) == '\'';
    if (mode == PLAIN && (c == '\'' || dollar_quote)) {
      if (dollar_quote) take(in);
      doc->quoted = true;
      if (!append_delimiter_quoted_text(doc, in, dollar_quote)) goto failed;
      if (!accept(in, '\'')) {
        incomplete = true;
        break;
      }
      continue;
    }
    bool double_quote = c == '"' && mode != MATH;
    if (!double_quote && !put_char(doc, c)) goto failed;
    enum DelimGroup group;
    enum DelimMode next_mode = PLAIN;
    if (double_quote) {
      if (mode == PLAIN) {
        mode = DOUBLE;
        continue;
      }
      doc->quoted = true;
      if (mode == DOUBLE) {
        mode = top && top->kind == INNER_QUOTE
          ? pop_delimiter(&stack, stack.depth)
          : PLAIN;
        continue;
      }
      group = INNER_QUOTE;
      next_mode = DOUBLE;
    } else if (c == '`') {
      group = BACK;
    } else if (c == '$') {
      if (!one_of(peek(*in), "{(")) {
        struct Input name = *in;
        parameter_name(&name, false);
        if (!append_name_spelling(doc, in, name.index)) goto failed;
        continue;
      }
      c = logical_take(in);
      if (!put_char(doc, c)) goto failed;
      group = c == '{' ? PARAM : CMD;
      if (group == PARAM && mode != PLAIN) next_mode = PARAM_DOUBLE;
      if (group == CMD && accept(in, '(')) {
        if (!put_char(doc, '(')) goto failed;
        group = ARITH;
        next_mode = MATH;
      }
    } else if (c == '(' && mode == MATH) {
      group = PAREN;
      next_mode = MATH;
    } else {
      if (
        top &&
        ((top->kind == PARAM && c == '}' && mode != DOUBLE) ||
          (mode == MATH && c == ')' && (top->kind == PAREN || accept(in, ')'))))
      ) {
        if (top->kind == ARITH && !put_char(doc, ')')) goto failed;
        mode = pop_delimiter(&stack, stack.depth);
      }
      continue;
    }
    struct DelimFrame *frame = push_delimiter(&stack, group, mode);
    if (!frame) goto failed;
    mode = next_mode;
    if (group == PARAM && !delimiter_parameter(in, doc, frame, &mode))
      goto failed;
  }
  ts_free(stack.frames);
  return stack.depth || mode != PLAIN || incomplete
    ? missing(plan, *in, DELIMITER_ENDING_GAP)
    : OK;
failed:
  ts_free(stack.frames);
  plan->failed = true;
  return UNHANDLED;
}

struct HereBound {
  const struct Document *doc;
  size_t after, end_position;
  size_t *prefix;
  size_t characters, scanned, matched;
};

static void skip_document_tabs(struct Input *line, const struct Document *doc) {
  if (doc->tabs)
    while (accept(line, '\t')) {
    }
}

static size_t match_byte(const struct HereBound *bound, size_t n, uint8_t c) {
  const struct Document *doc = bound->doc;
  while (n && (n == doc->length || doc->bytes[n] != c))
    n = bound->prefix[n - 1];
  return n + (doc->bytes[n] == c);
}

static bool prepare_multiline(struct HereBound *bound) {
  const struct Document *doc = bound->doc;
  if (
    !doc->length ||
    (doc->bytes[0] & 0xc0) == 0x80 ||
    !memchr(doc->bytes, '\n', doc->length)
  )
    return true;
  size_t capacity = 0;
  bound->prefix = reserve(NULL, &capacity, doc->length, sizeof(*bound->prefix));
  if (!bound->prefix) return false;
  bound->prefix[0] = 0;
  bound->characters = 1;
  for (size_t i = 1; i < doc->length; i++) {
    bound->prefix[i] = match_byte(bound, bound->prefix[i - 1], doc->bytes[i]);
    bound->characters += (doc->bytes[i] & 0xc0) != 0x80;
  }
  return true;
}

static bool match_multiline(struct Input *line, struct HereBound *bound) {
  if (bound->characters > line->count - line->index) return false;
  size_t end = line->index + bound->characters;
  if (end < line->count && line->units[end].character != '\n') return false;
  if (bound->scanned < line->index) {
    bound->scanned = line->index;
    bound->matched = 0;
  }
  while (bound->scanned < end) {
    uint8_t bytes[4];
    size_t n = utf8((uint32_t)line->units[bound->scanned++].character, bytes);
    for (size_t i = 0; i < n; i++)
      bound->matched = match_byte(bound, bound->matched, bytes[i]);
  }
  if (bound->matched != bound->doc->length) return false;
  line->index = end;
  return true;
}

static bool match_line(struct Input *line, const struct Document *doc) {
  size_t used = 0;
  while (used < doc->length) {
    int32_t c = take(line);
    if (c == END_INPUT) return false;
    uint8_t bytes[4];
    size_t n = utf8((uint32_t)c, bytes);
    if (n > doc->length - used || memcmp(doc->bytes + used, bytes, n))
      return false;
    used += n;
  }
  return true;
}

static bool matches_end(struct Input line, struct HereBound *bound) {
  skip_document_tabs(&line, bound->doc);
  bool matched = bound->prefix ? match_multiline(&line, bound)
                               : match_line(&line, bound->doc);
  if (!matched) return false;
  if (accept(&line, '\n')) bound->end_position = consumed_end(line);
  else if (peek(line) == END_INPUT) bound->end_position = offset(line);
  else return false;
  bound->after = line.index;
  return true;
}

static void document_line(struct Input *in, size_t line_start) {
  while (in->index < in->count) {
    if (matches_end(*in, in->here)) {
      in->count = in->index;
      in->end = line_start;
      in->boundary = RECOVERY_RESUME;
      return;
    }
    struct Input line = *in;
    if (in->here->doc->quoted || !accept(&line, '\\') || !accept(&line, '\n'))
      return;
    in->index = line.index;
    line_start = consumed_end(*in);
  }
}

static int32_t take_text(struct Input *in) {
  int32_t c = take(in);
  if (c == '\n' && in->here) document_line(in, consumed_end(*in));
  return c;
}

enum { NESTING_LIMIT = 128 };

static enum Result commands(struct Plan *, struct Input *, enum TokenType);
static enum Result
nested(struct Plan *, struct Input *, enum TokenType, size_t, bool);

static enum Result
expansion(struct Plan *plan, struct Input *in, size_t start, bool quoted) {
  skip_continuations(in);
  if (accept(in, '{'))
    return nested(plan, in, BEGIN_PARAMETER_EXPANSION, start, quoted);
  if (accept(in, '(')) {
    skip_continuations(in);
    if (accept(in, '('))
      return nested(plan, in, BEGIN_ARITHMETIC_EXPANSION, start, false);
    return nested(plan, in, BEGIN_COMMAND_SUBSTITUTION, start, false);
  }
  if (!quoted && accept(in, '\''))
    return nested(plan, in, BEGIN_DOLLAR_SINGLE_QUOTED, start, false);
  parameter_name(in, false);
  return OK;
}

static enum Result word_part(struct Plan *plan, struct Input *in, bool quoted) {
  size_t start = offset(*in);
  int32_t c = take_text(in);
  if (c == '$') return expansion(plan, in, start, quoted);
  if (c == '`')
    return nested(plan, in, BEGIN_BACKQUOTE_SUBSTITUTION, start, quoted);
  if (c == '"') return nested(plan, in, BEGIN_DOUBLE_QUOTED, start, true);
  if (c == '\'' && !quoted)
    return nested(plan, in, BEGIN_SINGLE_QUOTED, start, false);
  if (c == '\\') take(in);
  return c < 0 ? UNHANDLED : OK;
}

static enum Result
quoted_text(struct Plan *plan, struct Input *in, enum TokenType kind) {
  int32_t closer = kind == BEGIN_DOUBLE_QUOTED ? '"' : '\'';
  while (peek(*in) != END_INPUT) {
    if (accept(in, closer)) return OK;
    if (kind == BEGIN_DOUBLE_QUOTED) {
      enum Result result = word_part(plan, in, true);
      if (result != OK) return result;
    } else if (kind == BEGIN_DOLLAR_SINGLE_QUOTED && accept(in, '\\')) {
      if (accept(in, 'c')) control_operand(in);
      else take_text(in);
    } else take_text(in);
  }
  enum TokenType gap = kind == BEGIN_DOUBLE_QUOTED ? DOUBLE_QUOTE_GAP
    : kind == BEGIN_SINGLE_QUOTED                  ? SINGLE_QUOTE_GAP
                                                   : DOLLAR_QUOTE_GAP;
  return missing(plan, *in, gap);
}

static enum Result arithmetic(struct Plan *plan, struct Input *in) {
  size_t parentheses = 0;
  for (;;) {
    skip_continuations(in);
    size_t start = offset(*in);
    int32_t c = take_text(in);
    if (c == END_INPUT) return missing(plan, *in, ARITHMETIC_ENDING_GAP);
    if (c == '(') parentheses++;
    if (c == ')') {
      if (parentheses) parentheses--;
      else {
        skip_continuations(in);
        if (accept(in, ')')) return OK;
      }
    } else if (c == '\\') take(in);
    else if (c == '$' || c == '`') {
      enum Result result = c == '$'
        ? expansion(plan, in, start, true)
        : nested(plan, in, BEGIN_BACKQUOTE_SUBSTITUTION, start, true);
      if (result != OK) return result;
    }
  }
}

static struct Fault
invalid_header_character(struct Input *in, enum TokenType kind) {
  size_t start = offset(*in);
  take(in);
  return (struct Fault){kind, start, start + 1};
}

static struct Fault parameter_header(struct Input *in, bool *quoted) {
  skip_continuations(in);
  int32_t first = peek(*in);
  size_t start = offset(*in);
  if (first == '}' || first == END_INPUT)
    return (struct Fault){PARAMETER_NAME_GAP, start, start};
  if (!parameter_name(in, true))
    return invalid_header_character(in, INVALID_PARAMETER_NAME);
  if (first == '#') {
    struct Input length = *in;
    int32_t second = peek(length);
    if (
      parameter_name(&length, true) &&
      (peek(length) == '}' || !one_of(second, "-?#"))
    ) {
      *in = length;
      if (peek(*in) != '}' && peek(*in) != END_INPUT) {
        size_t suffix = offset(*in);
        return (
          struct Fault
        ){PARAMETER_LENGTH_SUFFIX_ERROR, suffix, suffix + 1};
      }
      return (struct Fault){0};
    }
  }
  int32_t op = peek(*in);
  if (op == '}' || op == END_INPUT) return (struct Fault){0};
  start = offset(*in);
  bool colon = op == ':';
  if (colon) {
    logical_take(in);
    op = peek(*in);
    if (op == END_INPUT)
      return (struct Fault){PARAMETER_OPERATOR_GAP, offset(*in), offset(*in)};
    if (op == '}' && first == '#')
      return (struct Fault){PARAMETER_OPERATOR_ERROR, start, start + 1};
    if (!one_of(op, "-=?+}"))
      return invalid_header_character(in, PARAMETER_OPERATOR_ERROR);
  } else if (op == '#' || op == '%') {
    *quoted = false;
    logical_take(in);
    if (peek(*in) == op) logical_take(in);
    else if (first == '#' && peek(*in) == '}')
      return (struct Fault){PARAMETER_OPERATOR_ERROR, start, start + 1};
    return (struct Fault){0};
  } else if (!one_of(op, "-=?+"))
    return invalid_header_character(in, PARAMETER_OPERATOR_ERROR);
  logical_take(in);
  if (first == '#' && one_of(op, "+=") && peek(*in) == '}' && !colon)
    return (struct Fault){PARAMETER_OPERATOR_ERROR, start, start + 1};
  return (struct Fault){0};
}

static enum Result parameter(struct Plan *plan, struct Input *in, bool quoted) {
  struct Fault fault = parameter_header(in, &quoted);
  bool muted = plan->muted;
  if (fault.kind) plan->muted = true;
  enum Result result = OK;
  while (peek(*in) != '}' && peek(*in) != END_INPUT) {
    result = word_part(plan, in, quoted);
    if (result != OK) break;
  }
  plan->muted = muted;
  if (result == UNHANDLED) {
    if (!fault.kind || plan->failed) return result;
    in->index = in->count;
  }
  bool closed = peek(*in) == '}';
  if (fault.kind) {
    report(plan, fault, offset(*in), closed ? RECOVERY_RESUME : in->boundary);
    if (!closed) return TRUNCATED;
  } else if (result != OK) return result;
  else if (!closed) return missing(plan, *in, PARAMETER_ENDING_GAP);
  take(in);
  return OK;
}

static enum Result legacy(struct Plan *plan, struct Input *in, bool quoted) {
  struct Text body = {0};
  enum Result result = UNHANDLED;
  while (peek(*in) != '`' && peek(*in) != END_INPUT) {
    struct Unit unit = in->units[in->index++];
    if (unit.character == '\\') {
      if (accept(in, '\n')) continue;
      if (one_of(peek(*in), "\\$`") || (quoted && peek(*in) == '"'))
        unit = in->units[in->index++];
    }
    if (!append_unit(&body, unit)) {
      plan->failed = true;
      goto done;
    }
  }
  if (peek(*in) == END_INPUT) result = missing(plan, *in, BACKQUOTE_GAP);
  else {
    struct Input inner =
      {body.units, 0, body.count, offset(*in), RECOVERY_RESUME, NULL};
    result = commands(plan, &inner, BEGIN_BACKQUOTE_SUBSTITUTION);
    take(in);
    if (result == TRUNCATED) result = OK;
  }
done:
  ts_free(body.units);
  return result;
}

static enum Result nested(
  struct Plan *plan,
  struct Input *in,
  enum TokenType kind,
  size_t start,
  bool quoted
) {
  if (plan->nesting >= NESTING_LIMIT) {
    plan->failed = true;
    return UNHANDLED;
  }
  if (!open_owner(plan, kind, start)) return UNHANDLED;
  plan->nesting++;
  struct HereBound *bound = in->here;
  if (
    kind == BEGIN_COMMAND_SUBSTITUTION || kind == BEGIN_BACKQUOTE_SUBSTITUTION
  )
    in->here = NULL;
  enum Result result;
  switch (kind) {
    case BEGIN_PARAMETER_EXPANSION:
      result = parameter(plan, in, quoted);
      break;
    case BEGIN_ARITHMETIC_EXPANSION:
      result = arithmetic(plan, in);
      break;
    case BEGIN_BACKQUOTE_SUBSTITUTION:
      result = legacy(plan, in, quoted);
      break;
    case BEGIN_COMMAND_SUBSTITUTION:
      result = commands(plan, in, kind);
      break;
    default:
      result = quoted_text(plan, in, kind);
      break;
  }
  in->here = bound;
  plan->nesting--;
  close_owner(plan, result == OK ? consumed_end(*in) : offset(*in));
  return result;
}

static enum Result
read_word(struct Plan *plan, struct Input *in, struct Token *token) {
  char spelling[sizeof("continue")] = {0};
  size_t length = 0;
  size_t beginning = in->index;
  bool plain = true, name = true, first = true;
  if (!open_owner(plan, BEGIN_WORD, token->start)) return UNHANDLED;
  enum Result result = OK;
  for (;;) {
    skip_continuations(in);
    int32_t c = peek(*in);
    if (delimiter(c)) break;
    if (name) {
      if (c == '=' && !first) token->assignment = true;
      name = letter(c) || (!first && digit(c));
    }
    if (
      plain &&
      c > 0 &&
      c < 128 &&
      length < sizeof(spelling) - 1 &&
      !one_of(c, "'\"\\$`")
    )
      spelling[length++] = (char)c;
    else plain = false;
    result = word_part(plan, in, false);
    if (result != OK) break;
    first = false;
  }
  token->kind = plain ? keyword(spelling) : WORD;
  token->name = name;
  token->function_name = name && (!plain || allowed_function(spelling));
  token->opening = plan->frames[plan->depth - 1].opening;
  token->end = result == OK ? lexeme_end(*in, beginning) : offset(*in);
  close_owner(plan, token->end);
  return result;
}

static void skip_layout(struct Input *in) {
  for (;;) {
    skip_continuations(in);
    if (one_of(peek(*in), " \t")) take(in);
    else if (accept(in, '#')) skip_line(in);
    else return;
  }
}

static bool descriptor(struct Input in) {
  if (!digit(peek(in))) return false;
  logical_take(&in);
  return one_of(peek(in), "<>");
}

static enum Result
next_token(struct Plan *plan, struct Input *in, struct Token *t) {
  size_t beginning = in->index;
  t->start = offset(*in);
  int32_t c = peek(*in);
  if (descriptor(*in)) {
    logical_take(in);
    c = peek(*in);
  }
  if (!delimiter(c)) return read_word(plan, in, t);
  take(in);
  if (c == END_INPUT) t->kind = END;
  else if (c == '\n') t->kind = NEWLINE;
  else if (c == '(') t->kind = LEFT;
  else if (c == ')') t->kind = RIGHT;
  else {
    skip_continuations(in);
    if (c == ';') t->kind = accept(in, ';') ? DOUBLE_SEMI : SEMI;
    else if (c == '|') t->kind = accept(in, '|') ? OR : PIPE;
    else if (c == '&') t->kind = accept(in, '&') ? AND : AMP;
    else {
      t->kind = REDIRECT;
      if (c == '<' && accept(in, '<')) {
        skip_continuations(in);
        t->redirect = accept(in, '-') ? HERE_TABS : HERE;
      } else if (c == '>' && one_of(peek(*in), ">&|")) take(in);
      else if (c == '<' && one_of(peek(*in), ">&")) take(in);
    }
  }
  t->end = lexeme_end(*in, beginning);
  return OK;
}

struct Documents {
  struct Document *items;
  size_t count, capacity;
};

static enum Result read_redirect(
  struct Plan *plan,
  struct Input *in,
  struct Documents *queue,
  struct Token *op
) {
  if (!open_owner(plan, BEGIN_IO_REDIRECT, op->start)) return UNHANDLED;
  skip_layout(in);
  size_t at = offset(*in);
  op->end = at;
  enum Result result = OK;
  if (delimiter(peek(*in)) || descriptor(*in)) {
    report(
      plan,
      (struct Fault){REDIRECT_TARGET_GAP, at, at},
      at,
      peek(*in) == END_INPUT ? in->boundary : RECOVERY_RESUME
    );
    if (peek(*in) == END_INPUT) result = TRUNCATED;
  } else if (op->redirect == FILE_REDIRECT) {
    struct Token target = {.start = at};
    result = read_word(plan, in, &target);
    op->end = target.end;
  } else {
    size_t beginning = in->index;
    struct Document doc = {.tabs = op->redirect == HERE_TABS};
    result = read_delimiter(plan, in, &doc);
    op->end = result == OK ? lexeme_end(*in, beginning) : offset(*in);
    if (result == OK) {
      struct Document *items =
        reserve(queue->items, &queue->capacity, queue->count + 1, sizeof(doc));
      if (items) {
        queue->items = items;
        items[queue->count++] = doc;
      } else {
        plan->failed = true;
        result = UNHANDLED;
      }
    }
    if (result != OK) ts_free(doc.bytes);
  }
  close_owner(plan, op->end);
  return result;
}

static enum Result read_document(
  struct Plan *plan,
  struct Input *in,
  const struct Document *doc,
  size_t *position
) {
  if (!open_owner(plan, BEGIN_HERE_DOCUMENT, *position)) return UNHANDLED;
  enum Result result = OK;
  struct Input body = *in;
  struct HereBound bound =
    {.doc = doc, .after = in->count, .end_position = in->end};
  if (body.index < body.count && !prepare_multiline(&bound)) {
    close_owner(plan, *position);
    plan->failed = true;
    return UNHANDLED;
  }
  body.here = &bound;
  document_line(&body, *position);
  bool empty = body.index == body.count;
  while (peek(body) != END_INPUT) {
    if (doc->quoted) {
      skip_line(&body);
      take_text(&body);
      continue;
    }
    size_t start = offset(body);
    int32_t c = take_text(&body);
    if (c == '$') result = expansion(plan, &body, start, true);
    else if (c == '`')
      result = nested(plan, &body, BEGIN_BACKQUOTE_SUBSTITUTION, start, true);
    else if (c == '\\' && one_of(peek(body), "\\$`\n")) take(&body);
    if (result != OK) break;
  }
  if (plan->held) {
    struct Input name = *in;
    name.count = body.count;
    skip_document_tabs(&name, doc);
    bool assignment = doc->quoted && letter(peek(name));
    while (letter(peek(name)) || digit(peek(name))) take(&name);
    *plan->held = (struct Token){
      .kind = WORD,
      .assignment = assignment && peek(name) == '=',
      .function_name = empty
    };
  }
  in->index = bound.after;
  *position = bound.end_position;
  ts_free(bound.prefix);
  close_owner(plan, *position);
  if (
    result == TRUNCATED &&
    body.boundary == RECOVERY_RESUME &&
    body.count < in->count
  )
    result = OK;
  return result;
}

static enum Result read_documents(
  struct Plan *plan,
  struct Input *in,
  struct Documents *q,
  size_t position
) {
  enum Result result = OK;
  for (size_t i = 0; i < q->count; i++) {
    if (result == OK) result = read_document(plan, in, &q->items[i], &position);
    ts_free(q->items[i].bytes);
  }
  q->count = 0;
  return plan->failed ? UNHANDLED : result;
}

static void recover_issue(
  struct Plan *plan,
  struct Token t,
  enum TokenType fault,
  bool unowned,
  size_t at,
  enum TokenType boundary
) {
  if (plan->muted || t.start < plan->position) return;
  if (unowned) {
    publish_owners(plan);
    source_to(plan, t.start);
    emit(plan, UNOWNED, t.start);
  }
  size_t end =
    fault == INVALID_NAME || fault == UNEXPECTED_TOKEN ? t.end : t.start;
  report(plan, (struct Fault){fault, t.start, end}, at, boundary);
}

static bool for_header_boundary(struct Input *in) {
  skip_layout(in);
  struct Input probe = *in;
  int32_t first = logical_take(&probe);
  if (first == '\n') return true;
  if (first == ';') return peek(probe) != ';';
  int32_t second = logical_take(&probe);
  return ((first == 'd' && second == 'o') || (first == 'i' && second == 'n')) &&
    delimiter(peek(probe));
}

static bool continuation_boundary(
  const struct Plan *plan,
  size_t base,
  enum TokenType scope,
  enum Lexeme k
) {
  if (k == SEMI || k == AMP || k == NEWLINE) return true;
  size_t depth = plan->depth - 1;
  while (depth > base && plan->frames[depth - 1].stage == RUNNING) depth--;
  if (depth > base) return clause_delimiter(&plan->frames[depth - 1], k, EMPTY);
  return (scope == BEGIN_COMMAND_SUBSTITUTION && k == RIGHT) ||
    (scope == BEGIN_BACKQUOTE_SUBSTITUTION && legacy_stop(k));
}

static bool fragment_boundary(
  const struct Frame *outer,
  enum Lexeme k,
  const struct List *list
) {
  if (k == NEWLINE || k == SEMI || k == AMP) return true;
  return outer &&
    (substitution_end(outer->kind, k, list) ||
      clause_delimiter(outer, k, list->position));
}

static void start_simple(struct List *list, struct Token word) {
  list->candidate = word;
  list->standalone = !word.assignment;
  list->position = SIMPLE;
  list->end = word.end;
}

struct CommandSource {
  struct Input *input;
  enum TokenType kind;
  struct Documents pending;
};

static enum Header clause_token(
  struct Plan *plan,
  const struct CommandSource *source,
  struct Frame *f,
  struct List *list,
  struct Token t
) {
  if (t.kind == RIGHT && (f->stage == CASE_ITEM || f->stage == CASE_PATTERN)) {
    recover_issue(plan, t, PATTERN_GAP, false, t.start, RECOVERY_RESUME);
    f->stage = CASE_END_PATTERN;
  }
  enum Header h = header(f, t, list);
  if (h == CONSUMED) return h;
  if (h == BAD_HEADER) {
    struct Input *in = source->input;
    enum TokenType fault = f->stage == FOR_NAME && word_token(t.kind)
      ? INVALID_NAME
      : expected(f, list->position);
    if (fault == INVALID_NAME && for_header_boundary(in)) {
      recover_issue(plan, t, fault, false, offset(*in), RECOVERY_RESUME);
      f->stage = FOR_IN;
      return CONSUMED;
    }
    if (
      f->kind != BEGIN_COMMAND_CONTINUATION ||
      !continuation_boundary(plan, list->base, source->kind, t.kind)
    ) {
      in->index = in->count;
      recover_issue(plan, t, fault, false, offset(*in), in->boundary);
      return BAD_HEADER;
    }
    recover_issue(plan, t, COMMAND_GAP, false, t.start, RECOVERY_RESUME);
    close_owner(plan, t.start);
    list->position = COMPOUND;
    list->end = t.start;
    finish_wrappers(plan, list->base, t.start);
    f = current(plan, list->base);
  }
  if (!f) return LIST_TOKEN;
  if (!clause_delimiter(f, t.kind, list->position)) {
    if (
      list->position != REDIRECTED_COMPOUND ||
      !clause_delimiter(f, t.kind, SEPARATED)
    )
      return LIST_TOKEN;
    recover_issue(plan, t, UNEXPECTED_TOKEN, false, t.end, RECOVERY_RESUME);
  } else if (list->position == EMPTY && f->kind != BEGIN_CASE_CLAUSE)
    recover_issue(plan, t, COMMAND_GAP, false, t.start, RECOVERY_RESUME);
  advance_clause(plan, f, t, list);
  return CONSUMED;
}

static enum Result
command_list(struct Plan *, struct CommandSource *, const struct Token *);

static enum Result recover_command_token(
  struct Plan *plan,
  struct CommandSource *source,
  struct List *list,
  struct Token t
) {
  struct Input *in = source->input;
  const struct Frame *f = current(plan, list->base);
  bool root = !f && source->kind == START;
  enum TokenType fault =
    f && list->position == EMPTY ? expected(f, EMPTY) : UNEXPECTED_TOKEN;
  if (t.carried) {
    t.start = t.end = source->kind == BEGIN_BACKQUOTE_SUBSTITUTION
      ? plan->frames[list->base - 1].start + 1
      : lexeme_end(*in, 0);
    fault = UNEXPECTED_CARRIED_TOKEN;
  }
  bool separator = t.kind == SEMI || t.kind == AMP;
  bool resume = false;
  if (!f || fault == UNEXPECTED_TOKEN) {
    if (separator) resume = true;
    else {
      bool muted = plan->muted;
      plan->muted = true;
      enum Result scanned = command_list(plan, source, &t);
      plan->muted = muted;
      resume = scanned == OK && in->index < in->count;
    }
  }
  if (!resume) in->index = in->count;
  recover_issue(
    plan,
    t,
    fault,
    root,
    resume && separator ? t.end : offset(*in),
    resume ? RECOVERY_RESUME : in->boundary
  );
  if (!resume) return TRUNCATED;
  list->position = separator ? SEPARATED : COMPOUND;
  list->end = offset(*in);
  list->standalone = false;
  return OK;
}

static enum Result command_list(
  struct Plan *plan,
  struct CommandSource *source,
  const struct Token *fragment
) {
  struct Input *in = source->input;
  struct Documents *docs = &source->pending;
  struct List list = {.base = plan->depth};
  enum Result result = OK;
  if (
    fragment && !start_compound(plan, *fragment) && word_token(fragment->kind)
  )
    start_simple(&list, *fragment);
  while (!plan->failed) {
    struct Token t = {0};
    if (!plan->held) skip_layout(in);
    size_t token_index = in->index;
    if (
      is_compound(list.position) && !one_of(peek(*in), "<>") && !descriptor(*in)
    )
      finish_wrappers(plan, list.base, list.end);
    if (plan->held) {
      t = *plan->held;
      t.carried = true;
      t.opening = 0;
      plan->held = NULL;
      t.start = t.end = offset(*in);
    } else {
      result = next_token(plan, in, &t);
      if (result != OK) break;
    }
    enum Lexeme k = t.kind;
    bool word = word_token(k);
    if (
      list.position == SIMPLE &&
      k != REDIRECT &&
      !word &&
      !(k == LEFT && list.standalone)
    )
      finish_wrappers(plan, list.base, list.end);
    struct Frame *f = current(plan, list.base);
    if (
      fragment &&
      !f &&
      fragment_boundary(
        list.base ? &plan->frames[list.base - 1] : NULL,
        k,
        &list
      )
    ) {
      in->index = token_index;
      break;
    }
    if (k == END) {
      if (f) result = missing(plan, *in, expected(f, list.position));
      else if (!fragment && source->kind == BEGIN_COMMAND_SUBSTITUTION)
        result = missing(plan, *in, SUBSTITUTION_ENDING_GAP);
      break;
    }
    if (f) {
      enum Header h = clause_token(plan, source, f, &list, t);
      if (h == CONSUMED) continue;
      if (h == BAD_HEADER) {
        result = TRUNCATED;
        break;
      }
    }
    if (k == REDIRECT) {
      result = read_redirect(plan, in, docs, &t);
      if (result != OK) break;
      list.end = t.end;
      list.position = is_compound(list.position) ? REDIRECTED_COMPOUND : SIMPLE;
      list.standalone = false;
      continue;
    }
    if (k == NEWLINE) {
      if (is_command(list.position)) list.position = SEPARATED;
      if (docs->count) {
        result = read_documents(plan, in, docs, t.end);
        if (result != OK) break;
      }
      continue;
    }
    if (k == LEFT && list.position == SIMPLE && list.standalone) {
      struct Token name = list.candidate;
      if (name.carried) name.start = name.end = t.start;
      if (!begin_function(plan, name)) break;
      if (!name.function_name && !name.opening) {
        recover_issue(
          plan,
          name,
          name.carried ? INVALID_CARRIED_NAME : INVALID_NAME,
          false,
          t.start,
          RECOVERY_RESUME
        );
      }
      list.position = EMPTY;
      continue;
    }
    if (word && list.position == SIMPLE) {
      list.standalone = false;
      list.end = t.end;
      continue;
    }
    if (
      is_command(list.position) &&
      (k == SEMI || k == AMP || k == PIPE || k == AND || k == OR)
    ) {
      if (k == SEMI || k == AMP) list.position = SEPARATED;
      else {
        if (!begin_stage(
              plan,
              BEGIN_COMMAND_CONTINUATION,
              t.start,
              k == PIPE ? AFTER_PIPE : AFTER_AND
            ))
          break;
        list.position = EMPTY;
      }
      continue;
    }
    if (!is_command(list.position)) {
      if (k == WORD) {
        start_simple(&list, t);
        continue;
      }
      if (start_compound(plan, t)) {
        list.position = EMPTY;
        continue;
      }
      if (plan->failed) break;
    }
    if (
      !fragment &&
      plan->depth == list.base &&
      substitution_end(source->kind, k, &list)
    ) {
      if (source->kind == BEGIN_BACKQUOTE_SUBSTITUTION) {
        if (docs->count) {
          plan->held = &t;
          result = read_documents(plan, in, docs, t.end);
          plan->held = NULL;
        }
        in->index = in->count;
      }
      break;
    }
    if (fragment) {
      if (plan->depth > list.base) {
        in->index = in->count;
        result = TRUNCATED;
        break;
      }
      list.position = EMPTY;
      if (!start_compound(plan, t) && word) start_simple(&list, t);
      continue;
    }
    result = recover_command_token(plan, source, &list, t);
    if (result != OK) break;
  }
  while (plan->depth > list.base) close_owner(plan, offset(*in));
  return plan->failed ? UNHANDLED : result;
}

static enum Result
commands(struct Plan *plan, struct Input *in, enum TokenType scope) {
  struct CommandSource source = {.input = in, .kind = scope};
  enum Result result = command_list(plan, &source, NULL);
  for (size_t i = 0; i < source.pending.count; i++)
    ts_free(source.pending.items[i].bytes);
  ts_free(source.pending.items);
  return result;
}

static bool prepare(struct Scanner *scanner, TSLexer *lexer) {
  scanner->count = scanner->cursor = 0;
  lexer->mark_end(lexer);
  struct Text text = {0};
  size_t end = 0;
  struct Plan plan = {.scanner = scanner};
  while (!lexer->eof(lexer)) {
    if (
      lexer->lookahead != 0 &&
      !append_unit(&text, (struct Unit){lexer->lookahead, end})
    ) {
      plan.failed = true;
      break;
    }
    lexer->advance(lexer, false);
    end++;
  }
  if (!plan.failed) {
    struct Input in = {text.units, 0, text.count, end, RECOVERY_EOF, NULL};
    enum Result result = commands(&plan, &in, START);
    source_to(&plan, offset(in));
    if (result != UNHANDLED) emit(&plan, FINISH, end);
  }
  ts_free(plan.frames);
  ts_free(text.units);
  if (plan.failed) scanner->count = 0;
  return !plan.failed;
}

void *tree_sitter_diagnostic_dash_external_scanner_create(void) {
  return ts_calloc(1, sizeof(struct Scanner));
}

void tree_sitter_diagnostic_dash_external_scanner_destroy(void *payload) {
  struct Scanner *scanner = payload;
  if (scanner) ts_free(scanner->events);
  ts_free(scanner);
}

unsigned tree_sitter_diagnostic_dash_external_scanner_serialize(
  void *payload,
  char *buffer
) {
  const struct Scanner *scanner = payload;
  if (!scanner || !scanner->cursor) return 0;
  memcpy(buffer, &scanner->cursor, sizeof(scanner->cursor));
  return sizeof(scanner->cursor);
}

void tree_sitter_diagnostic_dash_external_scanner_deserialize(
  void *payload,
  const char *buffer,
  unsigned length
) {
  struct Scanner *scanner = payload;
  if (!scanner) return;
  scanner->cursor = 0;
  if (length == sizeof(scanner->cursor)) {
    memcpy(&scanner->cursor, buffer, length);
    if (scanner->cursor > scanner->count + 1) scanner->cursor = 0;
  }
}

bool tree_sitter_diagnostic_dash_external_scanner_scan(
  void *payload,
  TSLexer *lexer,
  const bool *valid
) {
  struct Scanner *scanner = payload;
  if (!scanner || (valid[START] && valid[FINISH])) return false;
  if (valid[START]) {
    if (!prepare(scanner, lexer)) return false;
    lexer->result_symbol = START;
  } else {
    if (!scanner->cursor || scanner->cursor > scanner->count) return false;
    struct Event event = scanner->events[scanner->cursor - 1];
    if (!valid[event.symbol] || (event.symbol == FINISH && !lexer->eof(lexer)))
      return false;
    for (size_t i = 0; i < event.length; i++) {
      if (lexer->eof(lexer)) return false;
      lexer->advance(lexer, false);
    }
    lexer->mark_end(lexer);
    lexer->result_symbol = (TSSymbol)event.symbol;
  }
  scanner->cursor++;
  return true;
}
