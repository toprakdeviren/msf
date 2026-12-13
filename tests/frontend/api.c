/* api.c — what frontend.h promises beyond the examples, checked: each line `ok WHAT` or
 * `FAIL WHAT`; the exit status 1 when one fails. With an SDK directory as the argument, the
 * interfaces too (msf_session_interface before analyze, an index made then loaded).
 *
 *   api [SDK [INDEX]] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "msf/frontend.h"
#include "msf/swift.h"

static int failed;

static void check(bool ok, const char *what) {
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  failed |= !ok;
}

static MsfSession *one(const char *text, unsigned flags) {
  MsfSessionOptions options = {.flags = flags};
  MsfSession *session = msf_session_new(&options);
  msf_session_add_source(session, "one.swift", text, strlen(text), NULL);
  return session;
}

static bool count_import(void *context, const MsfImport *import) {
  char *seen = context;
  strncat(seen, (const char *)import->name, import->length);
  strcat(seen, import->exported ? "! " : " ");
  return true;
}

typedef struct {
  size_t next;
  bool in_order;
} Order;

static void *square(void *context, size_t index) {
  size_t *value = malloc(sizeof *value);
  *value = index * index;
  return value;
}

static void in_order(void *context, size_t index, void *result) {
  Order *order = context;
  order->in_order &= order->next++ == index && *(size_t *)result == index * index;
  free(result);
}

int main(int argc, char **argv) {
  /* the results, kept */
  MsfSession *session = one("import Foundation\n@_exported import struct Swift.Int\nlet x = 1\n",
                            MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS);
  check(msf_session_analyze_each(session, NULL, NULL, NULL) == MSF_OK, "analyze_each");
  const MsfFile *file = msf_session_file(session, 0);
  check(file && file->parsed_ok && file->bound_ok && file->lexed->ntoks > 0 &&
            file->parsed->nnodes > 0 && file->bound->nrefs > 0,
        "a kept file: tokens, tree, bound");
  check(msf_session_file(session, 1) == NULL, "no file past the sources");
  char seen[256] = "";
  msf_scan_imports(&msf_lexer_tables_swift, file->text, file->lexed, count_import, seen);
  check(strcmp(seen, "Foundation Swift! ") == 0, "msf_scan_imports: names, @_exported");
  check(msf_session_add_source(session, "late.swift", "", 0, NULL) == -1, "no source after analyze");
  check(msf_session_analyze(session) == MSF_ERROR_USAGE, "analyze twice: MSF_ERROR_USAGE");
  check(msf_session_place_path(session, 0) && strcmp(msf_session_place_path(session, 0), "one.swift") == 0,
        "place path of a source");
  msf_session_free(session);

  MsfSession *operator_session = one("prefix operator ~^\nprefix func ~^<T>(_ x: T) -> T { x }\n",
                                     MSF_SESSION_KEEP);
  const MsfFile *operator_file = msf_session_analyze(operator_session) == MSF_OK
      ? msf_session_file(operator_session, 0) : NULL;
  bool operator_name = false;
  if (operator_file != NULL && operator_file->bound_ok) {
    const MsfSemaResult *bound = operator_file->bound;
    for (size_t index = 0; index < bound->ndecls; index++) {
      const MsfDecl *decl = &bound->decls[index];
      if (decl->node_kind == SWIFTN_Func && decl->name != MSF_SEMA_NO_NAME) {
        uint32_t length;
        const uint8_t *name = msf_names_text(bound->names, decl->name, &length);
        operator_name |= length == 2 && memcmp(name, "~^", length) == 0;
      }
    }
  }
  check(operator_name, "a generic operator declaration uses the HEAD leaf's spelling");
  msf_session_free(operator_session);

  MsfSession *precedence_session = one(
      "precedencegroup FirstGroup { higherThan: AdditionPrecedence }\n"
      "precedencegroup SecondGroup { higherThan: AdditionPrecedence }\n"
      "infix operator <+>: FirstGroup\n"
      "infix operator <^>: SecondGroup\n"
      "func <+> (left: Int, right: Int) -> Int { left + right }\n"
      "func <^> (left: Int, right: Int) -> Int { left + right }\n"
      "let x = 1 <+> 2 <^> 3\n"
      "let y = (1 <+> 2) <^> 3\n", MSF_SESSION_KEEP);
  bool unordered_at_first = false;
  size_t unordered_count = 0;
  if (msf_session_analyze(precedence_session) == MSF_OK) {
    const MsfFile *precedence_file = msf_session_file(precedence_session, 0);
    for (size_t index = 0; precedence_file != NULL && index < precedence_file->ndiagnostics; index++) {
      const MsfDiagnostic *diagnostic = &precedence_file->diagnostics[index];
      if (diagnostic->name != NULL && strcmp(diagnostic->name, "unrelated_precedence_groups") == 0) {
        unordered_count++;
        unordered_at_first = diagnostic->line == 7 && diagnostic->column == 11;
      }
    }
  }
  check(unordered_count == 1 && unordered_at_first, "unrelated precedence groups need parentheses");
  msf_session_free(precedence_session);

  MsfSemaConfigValue version = { .name = "swift", .value = "6.4" };
  MsfSessionOptions conditional_options = {
      .flags = MSF_SESSION_KEEP, .config_values = &version, .nconfig_values = 1,
  };
  const char *conditional_source =
      "#if swift(>=99)\nfunc gated( { }\nlet bad = \"\\q\"\n#endif\n"
      "#if false\nfunc ordinary( { }\n#endif\n"
      "#if false\n#if swift(>=5)\nfunc nested( { }\n#endif\n#endif\n";
  MsfSession *conditional_session = msf_session_new(&conditional_options);
  msf_session_add_source(conditional_session, "conditional_syntax.swift", conditional_source,
                         strlen(conditional_source), NULL);
  bool only_ordinary = msf_session_analyze(conditional_session) == MSF_OK;
  size_t syntax_diagnostics = 0;
  for (size_t index = 0; only_ordinary && index < msf_session_diagnostic_count(conditional_session); index++) {
    const MsfDiagnostic *diagnostic = msf_session_diagnostic(conditional_session, index);
    if (diagnostic->stage <= MSF_STAGE_PARSE) {
      syntax_diagnostics++;
      only_ordinary = diagnostic->line == 6;
    }
  }
  check(only_ordinary && syntax_diagnostics != 0, "version-guarded inactive syntax is quiet");
  msf_session_free(conditional_session);

  /* what fails, said */
  MsfSession *missing = msf_session_new(NULL);
  msf_session_add_file(missing, "tests/frontend/no-such-file.swift", NULL);
  check(msf_session_analyze(missing) == MSF_ERROR_READ, "a missing file: MSF_ERROR_READ");
  check(strstr(msf_session_error(missing), "no-such-file.swift") != NULL, "the error names it");
  msf_session_free(missing);
  MsfSession *bare = msf_session_new(NULL); /* neither an SDK nor an index */
  check(msf_session_interface(bare, "Swift") == NULL && strstr(msf_session_error(bare), "Swift") &&
            strstr(msf_session_error(bare), "neither an SDK nor an index"),
        "no SDK, no index: NULL, said why");
  msf_session_free(bare);

  /* `#if`: a name no value is given for is not known, or false where the values are all there are */
  static const MsfSemaConfigValue swift_version[] = {{"swift", "6.4.2"}};
  const char *conditional = "#if swift(>=6.4.2) && targetEnvironment(simulator)\nlet x = 1\n#endif\n";
  for (int complete = 0; complete < 2; complete++) {
    MsfSessionOptions given = {.flags = MSF_SESSION_KEEP | (complete ? MSF_SESSION_CONFIG_COMPLETE : 0),
                               .config_values = swift_version, .nconfig_values = 1};
    MsfSession *configured = msf_session_new(&given);
    msf_session_add_source(configured, "if.swift", conditional, strlen(conditional), NULL);
    const MsfFile *file = msf_session_analyze(configured) == MSF_OK ? msf_session_file(configured, 0) : NULL;
    check(file && file->nbranches == 1 &&
              file->branches[0].taken == (complete ? MSF_SEMA_BRANCH_NONE : MSF_SEMA_BRANCH_UNKNOWN),
          complete ? "MSF_SESSION_CONFIG_COMPLETE: a name not given is false"
                   : "#if: a name not given is not known");
    msf_session_free(configured);
  }

  /* the stages */
  session = one("let y = \"\\q\"\n", MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS);
  MsfSessionOptions lex_only = {.stage = MSF_STAGE_LEX, .flags = MSF_SESSION_KEEP};
  MsfSession *lexed = msf_session_new(&lex_only);
  msf_session_add_source(lexed, "lex.swift", "let y = 1 // c\n", 15, NULL);
  check(msf_session_analyze(lexed) == MSF_OK && !msf_session_file(lexed, 0)->parsed &&
            msf_session_file(lexed, 0)->lexed->ntoks > 5,
        "MSF_STAGE_LEX: tokens (trivia too), no tree");
  msf_session_free(lexed);
  check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 1 &&
            msf_session_diagnostic(session, 0)->stage == MSF_STAGE_LEX &&
            msf_session_diagnostic(session, 0)->name != NULL,
        "a lexer's diagnostic, its stage and name");
  check(msf_session_analyze(session) == MSF_ERROR_USAGE &&
            strstr(msf_session_error(session), "()") == NULL,
        "error without path has no empty parens");
  msf_session_free(session);

  /* msf_scan_imports edge cases */
  {
    const char *imp_src =
        "@_exported import A; import B\n"
        "@_exported\n"
        "import C\n"
        "func f(a: Int,\n"
        "import b: Bool) {}\n"
        "import return while D\n";
    MsfLexerResult imp_lex = {0};
    msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)imp_src, (uint32_t)strlen(imp_src), &imp_lex);
    msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)imp_src, &imp_lex);
    char seen[128] = "";
    msf_scan_imports(&msf_lexer_tables_swift, (const uint8_t *)imp_src, &imp_lex, count_import, seen);
    check(strcmp(seen, "A! B C! ") == 0,
          "msf_scan_imports: semicolon, multiline @_exported, param label, invalid kind");
    msf_lexer_free(&imp_lex);
  }

  /* non-associative operator chaining and field 0 */
  {
    MsfSession *bad = one("let x = 1 == 2 == true\n", MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS);
    check(msf_session_analyze(bad) == MSF_OK && msf_session_diagnostic_count(bad) == 1 &&
              msf_session_diagnostic(bad, 0)->name != NULL &&
              strcmp(msf_session_diagnostic(bad, 0)->name, "non_associative_operators") == 0 &&
              msf_parser_field(msf_session_file(bad, 0)->parsed,
                               (uint32_t)msf_session_file(bad, 0)->parsed->root, 0) == -1,
          "non-associative chain reports diagnostic; msf_parser_field(0) is -1");
    msf_session_free(bad);

    MsfSession *good = one("let x = (1 == 2) == true\n", MSF_SESSION_DIAGNOSTICS);
    check(msf_session_analyze(good) == MSF_OK && msf_session_diagnostic_count(good) == 0,
          "parenthesized non-associative operators allowed");
    msf_session_free(good);
  }

  /* the jobs (including duplicate and out-of-range first indices) */
  Order order = {0, true};
  static const size_t bad_first[] = {5, 5, 99999, 0};
  check(msf_jobs_run(4, 1000, bad_first, 4, square, in_order, &order) && order.in_order && order.next == 1000,
        "msf_jobs_run: every result, in order");

  /* the SDK's interfaces */
  if (argc > 1) {
    MsfSessionOptions options = {.sdk = argv[1], .index = argc > 2 ? argv[2] : NULL};
    for (int pass = 0; pass < (argc > 2 ? 2 : 1); pass++) {
      session = msf_session_new(&options);
      const char *text = "import Foundation\nlet d: Data = Data()\nlet n: Int = d.count\n";
      msf_session_add_source(session, "data.swift", text, strlen(text), NULL);
      const MsfInterface *foundation = msf_session_interface(session, "Foundation");
      check(foundation && foundation->module && strcmp(foundation->name, "Foundation") == 0 &&
                foundation->nimports > 0,
            pass ? "Foundation from the index" : "Foundation found before analyze");
      if (pass)
        check(foundation && foundation->from_index, "loaded from the index, not parsed");
      check(msf_session_add_source(session, "late.swift", "", 0, NULL) == -1,
            "no source after an interface is loaded");
      check(msf_session_interface(session, "NoSuchModule") == NULL &&
                strstr(msf_session_error(session), "NoSuchModule") != NULL,
            "no such interface: NULL, said why (the session goes on)");
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "bound with what it imports: no diagnostic");
      check(msf_session_interface_count(session) > 1 &&
                msf_session_interface_at(session, 0) == foundation,
            "the interfaces loaded, in order");
      msf_session_free(session);
    }

    /* Missing module reports sema's no_such_module diagnostic */
    MsfSessionOptions with_sdk = {.sdk = argv[1]};
    session = msf_session_new(&with_sdk);
    const char *missing_src = "import NoSuchModuleHere\nlet x = 1\n";
    msf_session_add_source(session, "missing.swift", missing_src, strlen(missing_src), NULL);
    check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 1 &&
              msf_session_diagnostic(session, 0)->name != NULL &&
              strcmp(msf_session_diagnostic(session, 0)->name, "no_such_module") == 0 &&
              msf_session_diagnostic(session, 0)->line == 1 &&
              msf_session_diagnostic(session, 0)->column == 8,
          "missing import reports no_such_module diagnostic with name and span");
    msf_session_free(session);

    /* Type-checker regressions */
    MsfSessionOptions sdk_keep = {
        .sdk = argv[1], .index = argc > 2 ? argv[2] : NULL,
        .sema_flags = MSF_SEMA_DECISIONS,
        .flags = MSF_SESSION_KEEP | MSF_SESSION_DIAGNOSTICS};

    /* 3a: parameter default values + @autoclosure default + mismatched default diagnostic */
    {
      const char *good =
          "func f(_ a: Int = 1, _ b: @autoclosure () -> Int = 2) -> Int { a + b() }\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "defaults.swift", good, strlen(good), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "default parameter values and @autoclosure defaults typecheck");
      const MsfFile *f = msf_session_file(session, 0);
      size_t nlit = 0;
      for (size_t i = 0; i < f->bound->nliterals; i++) {
        uint32_t node_id = f->bound->literals[i].node;
        if (node_id >= f->bound->nexpr_tys) continue;
        char buf[64];
        size_t n = msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                                       f->bound->module, f->bound->expr_tys[node_id], buf, sizeof buf);
        if (n > 0 && strcmp(buf, "Int") == 0) nlit++;
      }
      check(nlit == 2, "default parameter literals receive expected Int type");
      msf_session_free(session);

      const char *bad = "func f(_ a: Int = \"x\") {}\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "bad_default.swift", bad, strlen(bad), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 1 &&
                msf_session_diagnostic(session, 0)->name != NULL &&
                strcmp(msf_session_diagnostic(session, 0)->name, "convert_default") == 0,
            "mismatched default parameter value reports convert_default");
      msf_session_free(session);
    }

    /* 3b: prefix/postfix operator redeclaration and (5).debugDescription fallback */
    {
      const char *src =
          "prefix operator +++\n"
          "postfix operator +++\n"
          "prefix func +++(_ x: Int) -> Int { x }\n"
          "postfix func +++(_ x: Int) -> Int { x }\n"
          "let s = (5).debugDescription\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "ops_fallback.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "prefix/postfix operators and (5).debugDescription typecheck cleanly");
      msf_session_free(session);
    }

    /* 3c: observers, explicit accessor params, subscript/fn-property newValue, observed memberwise */
    {
      const char *src =
          "struct S {\n"
          "  var x: Int = 0 { willSet(nv) { _ = nv } didSet(ov) { _ = ov } }\n"
          "  var y: Int = 0 { didSet { _ = oldValue } }\n"
          "  var fn: (Int) -> Int { get { { $0 } } set { _ = newValue(1) } }\n"
          "  subscript(i: Int) -> Int { get { i } set { _ = newValue + i } }\n"
          "  var z: Int { get { 0 } set(v) { _ = v + 1 } }\n"
          "}\n"
          "let s = S(x: 1, y: 2)\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "observers.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "observers, accessor params, subscript/fn newValue, observed memberwise");
      msf_session_free(session);
    }

    /* 3d: negated literal single entry and local property wrapper initializer */
    {
      const char *src =
          "@propertyWrapper struct Clamped {\n"
          "  var wrappedValue: Int\n"
          "  init(wrappedValue: Int) { self.wrappedValue = wrappedValue }\n"
          "}\n"
          "func f() {\n"
          "  let neg = -1\n"
          "  @Clamped var local = 20\n"
          "  _ = neg + local\n"
          "}\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "literals_wrap.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "negated literal and local @propertyWrapper initializer typecheck");
      const MsfFile *f = msf_session_file(session, 0);
      size_t nlit = 0;
      bool saw_neg1 = false, saw_20 = false;
      for (size_t i = 0; i < f->bound->nliterals; i++) {
        const MsfSemaLiteralValue *lit = &f->bound->literals[i];
        if (lit->kind != MSF_SEMA_LITERAL_NUMBER) continue;
        nlit++;
        if (lit->integer && lit->negative && lit->magnitude == 1)
          saw_neg1 = true;
        if (lit->integer && !lit->negative && lit->magnitude == 20)
          saw_20 = true;
      }
      check(nlit == 2 && saw_neg1 && saw_20,
            "negated literal emits one entry (-1) and wrapped initializer (20) is typed");
      msf_session_free(session);
    }

    /* 3e: overrides — mutable over read-only allowed, read-only over mutable rejected, override init() */
    {
      const char *good =
          "class Base { var x: Int { 1 } }\n"
          "class Sub: Base {\n"
          "  override var x: Int { get { 2 } set {} }\n"
          "  override init() { super.init() }\n"
          "}\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "override_ok.swift", good, strlen(good), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0 &&
                msf_session_file(session, 0)->bound->noverrides == 2 &&
                msf_session_file(session, 0)->bound->overrides[0].known &&
                msf_session_file(session, 0)->bound->overrides[1].known,
            "mutable overriding read-only and override init() of implicit init");
      msf_session_free(session);

      const char *bad =
          "class Base { var x: Int = 1 }\n"
          "class Sub: Base { override var x: Int { 2 } }\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "override_bad.swift", bad, strlen(bad), NULL);
      check(msf_session_analyze(session) == MSF_OK &&
                msf_session_file(session, 0)->bound->noverrides == 1 &&
                !msf_session_file(session, 0)->bound->overrides[0].known,
            "read-only overriding mutable does not match superclass member");
      msf_session_free(session);
    }

    /* 3f: borrowing/consuming parameter modifiers in signature function shapes */
    {
      const char *src =
          "func take(_ x: borrowing Int, _ y: consuming String) {}\n"
          "let gf = take\n"
          "let plain: (Int, String) -> Void = take\n"
          "_ = (gf, plain)\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "ownership.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "borrowing/consuming function reference converts to plain function type");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_shape = false;
      for (size_t i = 0; f->bound->decl_tys && i < f->bound->ndecls; i++) {
        char buf[128];
        size_t n = msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                                       f->bound->module, f->bound->decl_tys[i], buf, sizeof buf);
        if (n > 0 && strstr(buf, "borrowing Int") && strstr(buf, "consuming String"))
          saw_shape = true;
      }
      check(saw_shape, "inferred function value preserves borrowing/consuming in type spelling");
      msf_session_free(session);
    }

    /* 3g: parameter-position `some P` and primary associated types */
    {
      const char *src =
          "protocol P {}\n"
          "struct S: P {}\n"
          "struct R: P {}\n"
          "func two(a: some P, b: some P) -> Int { 1 }\n"
          "func opt(_ x: (some P)?) {}\n"
          "func sum(_ xs: some Collection<Int>) -> Int { xs.reduce(0, +) }\n"
          "func sumGen<T: Collection<Int>>(_ xs: T) -> Int { xs.reduce(0, +) }\n"
          "let _ = two(a: S(), b: R())\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "opaque_params.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "parameter-position some P and primary associated types typecheck");
      const MsfFile *f = msf_session_file(session, 0);
      const MsfSemaResult *r = f->bound;
      MsfSemaTy a_ty = {0}, b_ty = {0}, x_ty = {0};
      uint32_t a_scope = 0, b_scope = 0, a_decl = 0;
      bool saw_a = false, saw_b = false, saw_x = false;
      for (size_t i = 0; i < r->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r->names, r->decls[i].name, &len);
        if (!nm) continue;
        if (len == 1 && nm[0] == 'a' && r->decls[i].type.kind == MSF_SEMA_TY_GENERIC_PARAM) {
          a_ty = r->decls[i].type;
          a_scope = r->decls[i].scope;
          a_decl = (uint32_t)i;
          saw_a = true;
        } else if (len == 1 && nm[0] == 'b' && r->decls[i].type.kind == MSF_SEMA_TY_GENERIC_PARAM) {
          b_ty = r->decls[i].type;
          b_scope = r->decls[i].scope;
          saw_b = true;
        } else if (len == 1 && nm[0] == 'x' && msf_sema_ty_is_optional(r->decls[i].type) &&
                   msf_sema_ty_inner(r->tyargs, r->decls[i].type).kind == MSF_SEMA_TY_GENERIC_PARAM) {
          x_ty = r->decls[i].type;
          saw_x = true;
        }
      }
      MsfDeclId da = saw_a ? msf_sema_param_decl(r, a_scope, a_ty.name) : (MsfDeclId){0};
      MsfDeclId db = saw_b ? msf_sema_param_decl(r, b_scope, b_ty.name) : (MsfDeclId){0};
      uint32_t slen = 0;
      const uint8_t *shown = saw_a ? msf_sema_name_shown(r->names, a_ty.name, &slen) : NULL;
      char xbuf[64] = {0};
      if (saw_x)
        msf_sema_ty_spelled(&msf_sema_tables_swift, r->names, r->tyargs, r->module, x_ty, xbuf,
                            sizeof xbuf);
      bool saw_two_call = false;
      int plus_one = 0;
      for (size_t i = 0; i < r->ndecisions; i++) {
        const MsfSemaDecision *dec = &r->decisions[i];
        if (dec->how != MSF_SEMA_DECIDED_ONE) continue;
        if (dec->nsubs == 2 && dec->nparams == 2) saw_two_call = true;
        if (dec->chosen.where == MSF_DECL_MEMBER && dec->chosen.module) {
          MsfDeclInfo info;
          if (msf_decl_info(dec->chosen, &info)) {
            uint32_t nlen = 0;
            const uint8_t *dnm =
                msf_names_text(msf_module_names(dec->chosen.module), info.name, &nlen);
            if (dnm && nlen == 1 && dnm[0] == '+') plus_one++;
          }
        }
      }
      check(saw_a && saw_b && a_ty.implicit_some && b_ty.implicit_some,
            "some P params have implicit_some MSF_SEMA_TY_GENERIC_PARAM");
      check(da.where == MSF_DECL_FILE && db.where == MSF_DECL_FILE && !msf_decl_same(da, db),
            "some P params map to distinct file param decls");
      check(msf_sema_decl_hidden_by(r, a_decl).where == MSF_DECL_NONE,
            "some P param has no hidden_by");
      check(shown && slen == 6 && memcmp(shown, "some P", 6) == 0,
            "some P param shown name is 'some P'");
      check(saw_x && strcmp(xbuf, "(some P)?") == 0,
            "(some P)? spells with parentheses");
      check(saw_two_call, "two(a: S(), b: R()) has nsubs==2");
      check(plus_one == 2, "Collection<Int> reduce + resolves in both some and generic");
      msf_session_free(session);

      const char *bad_same =
          "protocol P {}\n"
          "struct S: P {}\n"
          "struct R: P {}\n"
          "func same<T: P>(a: T, b: T) -> Int { 1 }\n"
          "let _ = same(a: S(), b: R())\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "same_t.swift", bad_same, strlen(bad_same), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 1,
            "shared <T: P> still rejects mismatched S and R arguments");
      msf_session_free(session);
    }

    /* 3h: msf_sema_conforms */
    {
      const char *src =
          "protocol MyP {}\n"
          "extension Int: MyP {}\n"
          "struct NonEq {}\n"
          "struct MyS: CustomStringConvertible { var description: String { \"\" } }\n"
          "enum Rawless { case a, b }\n"
          "func probe(\n"
          "  _ vInt: Int, _ vStr: String, _ vArrInt: [Int], _ vArr2: [[Int]],\n"
          "  _ vArrNonEq: [NonEq], _ vTup: (Int, Int), _ vMyS: MyS, _ vRawless: Rawless,\n"
          "  _ vAnyErr: any Error, _ vAnyCsc: any CustomStringConvertible,\n"
          "  _ pEq: (any Equatable).Type, _ pCmp: (any Comparable).Type, _ pHash: (any Hashable).Type,\n"
          "  _ pCK: (any CodingKey).Type, _ pCSC: (any CustomStringConvertible).Type,\n"
          "  _ pMyP: (any MyP).Type, _ pErr: (any Error).Type\n"
          ") {}\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "conforms_api.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "msf_sema_conforms probe file typechecks");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      MsfSemaTy tInt = {0}, tStr = {0}, tArrInt = {0}, tArr2 = {0}, tArrNonEq = {0}, tTup = {0},
                tMyS = {0}, tRawless = {0}, tAnyErr = {0}, tAnyCsc = {0};
      MsfDeclId dEq = {0}, dCmp = {0}, dHash = {0}, dCK = {0}, dCSC = {0}, dMyP = {0}, dErr = {0};
      for (size_t i = 0; i < r->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r->names, r->decls[i].name, &len);
        if (!nm) continue;
        MsfSemaTy ty = r->decls[i].type;
        if (len == 4 && !memcmp(nm, "vInt", 4)) tInt = ty;
        else if (len == 4 && !memcmp(nm, "vStr", 4)) tStr = ty;
        else if (len == 7 && !memcmp(nm, "vArrInt", 7)) tArrInt = ty;
        else if (len == 5 && !memcmp(nm, "vArr2", 5)) tArr2 = ty;
        else if (len == 9 && !memcmp(nm, "vArrNonEq", 9)) tArrNonEq = ty;
        else if (len == 4 && !memcmp(nm, "vTup", 4)) tTup = ty;
        else if (len == 4 && !memcmp(nm, "vMyS", 4)) tMyS = ty;
        else if (len == 8 && !memcmp(nm, "vRawless", 8)) tRawless = ty;
        else if (len == 7 && !memcmp(nm, "vAnyErr", 7)) tAnyErr = ty;
        else if (len == 7 && !memcmp(nm, "vAnyCsc", 7)) tAnyCsc = ty;
        else if (len == 3 && !memcmp(nm, "pEq", 3)) dEq = msf_sema_ty_decl(r, ty).decl;
        else if (len == 4 && !memcmp(nm, "pCmp", 4)) dCmp = msf_sema_ty_decl(r, ty).decl;
        else if (len == 5 && !memcmp(nm, "pHash", 5)) dHash = msf_sema_ty_decl(r, ty).decl;
        else if (len == 3 && !memcmp(nm, "pCK", 3)) dCK = msf_sema_ty_decl(r, ty).decl;
        else if (len == 4 && !memcmp(nm, "pCSC", 4)) dCSC = msf_sema_ty_decl(r, ty).decl;
        else if (len == 4 && !memcmp(nm, "pMyP", 4)) dMyP = msf_sema_ty_decl(r, ty).decl;
        else if (len == 4 && !memcmp(nm, "pErr", 4)) dErr = msf_sema_ty_decl(r, ty).decl;
      }
      const MsfSemaTables *st = &msf_sema_tables_swift;
      check(msf_sema_conforms(st, r, tInt, dEq) == MSF_SEMA_CONFORMS_YES, "Int: Equatable == 1");
      check(msf_sema_conforms(st, r, tInt, dCmp) == MSF_SEMA_CONFORMS_YES, "Int: Comparable == 1");
      check(msf_sema_conforms(st, r, tInt, dHash) == MSF_SEMA_CONFORMS_YES, "Int: Hashable == 1");
      check(msf_sema_conforms(st, r, tStr, dCK) == MSF_SEMA_CONFORMS_NO, "String: CodingKey == 0");
      check(msf_sema_conforms(st, r, tArrInt, dEq) == MSF_SEMA_CONFORMS_YES, "[Int]: Equatable == 1");
      check(msf_sema_conforms(st, r, tArr2, dEq) == MSF_SEMA_CONFORMS_YES, "[[Int]]: Equatable == 1");
      check(msf_sema_conforms(st, r, tArrNonEq, dEq) == MSF_SEMA_CONFORMS_NO, "[NonEq]: Equatable == 0");
      check(msf_sema_conforms(st, r, tTup, dEq) == MSF_SEMA_CONFORMS_NO, "(Int, Int): Equatable == 0");
      check(msf_sema_conforms(st, r, tMyS, dCSC) == MSF_SEMA_CONFORMS_YES &&
                msf_sema_conforms(st, r, tRawless, dEq) == MSF_SEMA_CONFORMS_YES &&
                msf_sema_conforms(st, r, tRawless, dHash) == MSF_SEMA_CONFORMS_YES &&
                msf_sema_conforms(st, r, tInt, dMyP) == MSF_SEMA_CONFORMS_YES,
            "msf_sema_conforms file struct, synthesized enum, and extension");
      check(msf_sema_conforms(st, r, tAnyErr, dErr) == MSF_SEMA_CONFORMS_YES &&
                msf_sema_conforms(st, r, tAnyCsc, dCSC) == MSF_SEMA_CONFORMS_NO,
            "msf_sema_conforms existential self-conformance (Error yes, CSC no)");
      msf_session_free(session);

      /* Open session without SDK/known imports: non-conforming query returns UNKNOWN (-1) */
      MsfSessionOptions open_opts = {.flags = MSF_SESSION_KEEP};
      const char *open_src = "import UnknownMod\nprotocol LocalP {}\nstruct LocalS {}\nfunc q(_ a: LocalS, _ p: (any LocalP).Type) {}\n";
      session = msf_session_new(&open_opts);
      msf_session_add_source(session, "open_conforms.swift", open_src, strlen(open_src), NULL);
      check(msf_session_analyze(session) == MSF_OK, "open session for msf_sema_conforms");
      const MsfSemaResult *or = msf_session_file(session, 0)->bound;
      MsfSemaTy tLocalS = {0};
      MsfDeclId dLocalP = {0};
      for (size_t i = 0; i < or->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(or->names, or->decls[i].name, &len);
        if (nm && len == 1 && nm[0] == 'a') tLocalS = or->decls[i].type;
        if (nm && len == 1 && nm[0] == 'p') dLocalP = msf_sema_ty_decl(or, or->decls[i].type).decl;
      }
      check(msf_sema_conforms(st, or, tLocalS, dLocalP) == MSF_SEMA_CONFORMS_UNKNOWN,
            "msf_sema_conforms returns UNKNOWN when imports are open");
      msf_session_free(session);
    }

    /* 3i: compactMap ternary join, generic witness inference, and OptionSet associatedtype default */
    {
      const char *src =
          "let cmv = [\"a\": 1, \"b\": 2].compactMapValues { $0 % 2 == 0 ? $0 : nil }\n"
          "let cm = [1, 2, 3].compactMap { $0 > 1 ? $0 : nil }\n"
          "let dbl = true ? 1 : 2.5\n"
          "protocol Container {\n"
          "  associatedtype Element\n"
          "  mutating func push(_ x: Element)\n"
          "  var top: Element? { get }\n"
          "}\n"
          "struct Stack<T>: Container {\n"
          "  mutating func push(_ x: T) {}\n"
          "  var top: T? { nil }\n"
          "}\n"
          "func first<K: Container>(_ k: K) -> K.Element? { k.top }\n"
          "var y = Stack<Int>()\n"
          "let r = first(y)\n"
          "struct MyOpts: OptionSet {\n"
          "  let rawValue: Int\n"
          "  static let opt1 = MyOpts(rawValue: 1)\n"
          "}\n"
          "var s: MyOpts = [.opt1]\n"
          "let _ = s.insert(.opt1)\n"
          "_ = (cmv, cm, dbl, r)\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "solver_regressions.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "compactMapValues/compactMap ternary, true ? 1 : 2.5, generic witness, and OptionSet");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      bool r_is_int_opt = false, dbl_is_double = false;
      for (size_t i = 0; r->decl_tys && i < r->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r->names, r->decls[i].name, &len);
        if (!nm) continue;
        char buf[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, r->names, r->tyargs, r->module, r->decl_tys[i],
                            buf, sizeof buf);
        if (len == 1 && nm[0] == 'r' && strcmp(buf, "Int?") == 0) r_is_int_opt = true;
        if (len == 3 && !memcmp(nm, "dbl", 3) && strcmp(buf, "Double") == 0) dbl_is_double = true;
      }
      check(r_is_int_opt && dbl_is_double,
            "first(Stack<Int>()) infers Int? and true ? 1 : 2.5 infers Double");
      msf_session_free(session);
    }

    /* 3j: metatype and generic typealiases (`AnyClass`, `Pair<T>`) */
    {
      const char *good =
          "class MyC {}\n"
          "typealias Pair<T> = (T, T)\n"
          "let c: AnyClass = MyC.self\n"
          "let p: Pair<Int> = (1, 2)\n"
          "let sum = p.0 + p.1\n"
          "_ = (c, sum)\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "meta_gen_alias.swift", good, strlen(good), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "AnyClass metatype alias and generic Pair<Int> alias typecheck");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      bool anyclass_ok = false, sum_is_int = false;
      for (size_t i = 0; i < r->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r->names, r->decls[i].name, &len);
        if (!nm) continue;
        if (len == 1 && nm[0] == 'c') {
          MsfSemaTypeDecl td = msf_sema_ty_decl(r, r->decls[i].type);
          if (td.status == MSF_SEMA_TYPE_ALIAS && td.aliased.kind == MSF_SEMA_TY_METATYPE)
            anyclass_ok = true;
        }
        if (r->decl_tys && len == 3 && !memcmp(nm, "sum", 3)) {
          char buf[64] = {0};
          msf_sema_ty_spelled(&msf_sema_tables_swift, r->names, r->tyargs, r->module,
                              r->decl_tys[i], buf, sizeof buf);
          if (strcmp(buf, "Int") == 0) sum_is_int = true;
        }
      }
      check(anyclass_ok && sum_is_int,
            "AnyClass resolves to MSF_SEMA_TYPE_ALIAS(TYPE) and Pair<Int>.0 + .1 is Int");
      msf_session_free(session);
    }

    /* 3k: member typealiases, nested generic types, outer-alias nested types, shadowed nested types */
    {
      const char *src =
          "let filtered = [\"a\": 1, \"b\": 2].filter { $0.value >= 2 }\n"
          "func iter(_ s: String) {\n"
          "  var it = s.enumerated().makeIterator()\n"
          "  let next = it.next()\n"
          "  var zit = zip([1], [\"x\"]).makeIterator()\n"
          "  let znext = zit.next()\n"
          "  let idx = s.indices.startIndex\n"
          "  for ch in Mirror(reflecting: s).children { _ = ch.value }\n"
          "  _ = (next, znext, idx)\n"
          "}\n"
          "typealias D = CollectionDifference<String>\n"
          "let cs: [D.Change] = []\n"
          "enum DecodingError: Error {\n"
          "  struct Context { let msg: String }\n"
          "  case dataCorrupted(Context)\n"
          "}\n"
          "func g(_ ctx: DecodingError.Context) { _ = ctx.msg }\n"
          "_ = (filtered, cs)\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "member_aliases.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Dictionary.Element filter, Enumerated/Zip Iterator.Element, DefaultIndices.Index, Mirror.Child, D.Change, shadowed DecodingError.Context");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      bool next_ok = false, znext_ok = false, idx_ok = false, ctx_declared = false;
      for (size_t i = 0; r->decl_tys && i < r->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r->names, r->decls[i].name, &len);
        if (!nm) continue;
        char buf[128] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, r->names, r->tyargs, r->module,
                            r->decl_tys[i], buf, sizeof buf);
        if (len == 4 && !memcmp(nm, "next", 4) && strcmp(buf, "(offset: Int, element: Character)?") == 0)
          next_ok = true;
        if (len == 5 && !memcmp(nm, "znext", 5) && strcmp(buf, "(Int, String)?") == 0)
          znext_ok = true;
        if (len == 3 && !memcmp(nm, "idx", 3) && strcmp(buf, "String.Index") == 0)
          idx_ok = true;
        if (len == 3 && !memcmp(nm, "ctx", 3)) {
          MsfSemaTypeDecl td = msf_sema_ty_decl(r, r->decl_tys[i]);
          if (td.status == MSF_SEMA_TYPE_DECLARED) ctx_declared = true;
        }
      }
      check(next_ok, "EnumeratedSequence.Iterator.next() infers (offset: Int, element: Character)?");
      check(znext_ok, "Zip2Sequence.Iterator.next() infers (Int, String)?");
      check(idx_ok, "DefaultIndices<String>.startIndex infers String.Index");
      check(ctx_declared, "shadowed DecodingError.Context resolves as DECLARED");
      msf_session_free(session);
    }

    /* 3l: VALUE type parameters in extensions and unannotated generic enum case calls */
    {
      const char *src =
          "extension Optional {\n"
          "  struct Box { let value: Wrapped? }\n"
          "  func direct() -> Wrapped? { self }\n"
          "}\n"
          "extension Collection {\n"
          "  func check(_ p: (Element) -> Bool) -> Element? { first }\n"
          "}\n"
          "enum EBox<T> { case wrap([T]) }\n"
          "func takeBox<U>(_ b: EBox<U>) -> U? { nil }\n"
          "let got = takeBox(EBox.wrap([1.5, 2.5]))\n"
          "_ = got\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "ext_params_enum_case.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "extension Optional/Collection params and EBox.wrap([1.5, 2.5]) typecheck");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      bool value_param = false, check_self_elem = false, got_double_opt = false;
      bool unknown_wrapped_or_elem = false;
      for (size_t i = 0; i < r->ntype_decls; i++) {
        if (r->type_decls[i].status != MSF_SEMA_TYPE_UNKNOWN) continue;
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r->names, r->type_decls[i].name, &len);
        if (nm && len == 7 && !memcmp(nm, "Wrapped", 7))
          unknown_wrapped_or_elem = true;
      }
      for (size_t i = 0; r->decl_tys && i < r->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r->names, r->decls[i].name, &len);
        if (!nm) continue;
        if (len == 5 && !memcmp(nm, "value", 5) && msf_sema_ty_is_optional(r->decls[i].type) &&
            msf_sema_ty_inner(r->tyargs, r->decls[i].type).kind == MSF_SEMA_TY_GENERIC_PARAM)
          value_param = true;
        if (len == 5 && !memcmp(nm, "check", 5)) {
          char buf[128] = {0};
          msf_sema_ty_spelled(&msf_sema_tables_swift, r->names, r->tyargs, r->module,
                              r->decl_tys[i], buf, sizeof buf);
          if (strstr(buf, "(Self.Element) -> Bool")) check_self_elem = true;
        }
        if (len == 3 && !memcmp(nm, "got", 3)) {
          char buf[64] = {0};
          msf_sema_ty_spelled(&msf_sema_tables_swift, r->names, r->tyargs, r->module,
                              r->decl_tys[i], buf, sizeof buf);
          if (strcmp(buf, "Double?") == 0) got_double_opt = true;
        }
      }
      check(value_param, "extension Optional nested Box.value is MSF_SEMA_TY_PARAM");
      check(check_self_elem, "extension Collection check uses (Self.Element) -> Bool");
      check(!unknown_wrapped_or_elem, "Wrapped/Element do not appear as UNKNOWN in type_decls");
      check(got_double_opt, "EBox.wrap([1.5, 2.5]) infers Double?");
      msf_session_free(session);
    }

    /* 4a: Module-local typealias Index = Int does not shadow Swift.Int in Range<Data.Index> */
    {
      const char *f1 =
          "public struct MyData {\n"
          "  public typealias Index = Int\n"
          "}\n";
      const char *f2 =
          "extension MyData {\n"
          "  public func slice(_ r: Range<MyData.Index>) -> Range<Int> { r }\n"
          "}\n";
      MsfSessionOptions mod_opts = sdk_keep;
      mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions src_opts = {.module = "MData"};
      session = msf_session_new(&mod_opts);
      msf_session_add_source(session, "mydata1.swift", f1, strlen(f1), &src_opts);
      msf_session_add_source(session, "mydata2.swift", f2, strlen(f2), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "module typealias Index = Int preserves Swift.Int in Range<MyData.Index>");
      msf_session_free(session);
    }

    /* 4b: Cross-file some RangeExpression<Index> with dotted primary arg + Publishers.Output */
    {
      const char *f1 =
          "public protocol ASProto {}\n"
          "public struct ASSub: ASProto {}\n"
          "public struct AS: ASProto {\n"
          "  public struct Index: Comparable {\n"
          "    var u: Int = 0\n"
          "    public static func < (a: Index, b: Index) -> Bool { a.u < b.u }\n"
          "  }\n"
          "  public mutating func replaceSubrange(_ range: some RangeExpression<Index>, with s: some ASProto) {}\n"
          "}\n"
          "public enum Pubs {\n"
          "  public struct Output<Up> {}\n"
          "}\n";
      const char *f2 =
          "extension AS {\n"
          "  public subscript(bounds: some RangeExpression<Index>) -> ASSub {\n"
          "    get { ASSub() }\n"
          "    set { replaceSubrange(bounds, with: newValue) }\n"
          "  }\n"
          "}\n"
          "public protocol Pub { associatedtype Output }\n"
          "extension Pubs {\n"
          "  public struct Filter<Up: Pub>: Pub {\n"
          "    public typealias Output = Up.Output\n"
          "    public let pred: (Up.Output) -> Bool\n"
          "  }\n"
          "}\n"
          "extension Pubs.Filter {\n"
          "  public func filter(_ p: @escaping (Output) -> Bool) -> (Up.Output) -> Bool {\n"
          "    let f = self.pred\n"
          "    return { f($0) && p($0) }\n"
          "  }\n"
          "}\n";
      MsfSessionOptions mod_opts = sdk_keep;
      mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions src_opts = {.module = "MAttr"};
      session = msf_session_new(&mod_opts);
      msf_session_add_source(session, "attr1.swift", f1, strlen(f1), &src_opts);
      msf_session_add_source(session, "attr2.swift", f2, strlen(f2), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "cross-file some RangeExpression<Index> and extension Pubs.Filter typealias Output pass");
      msf_session_free(session);
    }

    /* 4c: Single-module Combine Scheduler + DispatchQueue.SchedulerTimeType.Stride */
    {
      const char *fa =
          "public protocol MiniCancel {}\n"
          "public protocol MiniSched<SchedulerTimeType> {\n"
          "  associatedtype SchedulerTimeType: Strideable\n"
          "  associatedtype SchedulerOptions\n"
          "  var minimumTolerance: Self.SchedulerTimeType.Stride { get }\n"
          "  func schedule(after date: Self.SchedulerTimeType, interval: Self.SchedulerTimeType.Stride, tolerance: Self.SchedulerTimeType.Stride, options: Self.SchedulerOptions?, _ action: @escaping () -> Void) -> any MiniCancel\n"
          "}\n";
      const char *fb =
          "public class MiniQueue {}\n"
          "extension MiniQueue {\n"
          "  public struct SchedulerTimeType: Strideable {\n"
          "    public struct Stride: Comparable, SignedNumeric, ExpressibleByFloatLiteral {\n"
          "      public var magnitude: Int = 0\n"
          "      public init(integerLiteral value: Int) {}\n"
          "      public init(floatLiteral value: Double) {}\n"
          "      public init?<T: BinaryInteger>(exactly source: T) { nil }\n"
          "      public static func < (a: Stride, b: Stride) -> Bool { false }\n"
          "      public static func + (a: Stride, b: Stride) -> Stride { a }\n"
          "      public static func - (a: Stride, b: Stride) -> Stride { a }\n"
          "      public static func * (a: Stride, b: Stride) -> Stride { a }\n"
          "      public static func *= (a: inout Stride, b: Stride) {}\n"
          "      public static func == (a: Stride, b: Stride) -> Bool { true }\n"
          "    }\n"
          "    public func distance(to other: SchedulerTimeType) -> Stride { Stride(integerLiteral: 0) }\n"
          "    public func advanced(by n: Stride) -> SchedulerTimeType { self }\n"
          "  }\n"
          "  public struct SchedulerOptions {}\n"
          "  public var minimumTolerance: SchedulerTimeType.Stride { SchedulerTimeType.Stride(integerLiteral: 0) }\n"
          "}\n";
      const char *fc =
          "extension MiniQueue: MiniSched {\n"
          "  public func schedule(after date: SchedulerTimeType, interval: SchedulerTimeType.Stride, tolerance: SchedulerTimeType.Stride, options: SchedulerOptions?, _ action: @escaping () -> Void) -> any MiniCancel { fatalError() }\n"
          "  public func schedule(after date: SchedulerTimeType, interval: SchedulerTimeType.Stride, _ action: @escaping () -> Void) -> any MiniCancel {\n"
          "    return schedule(after: date, interval: interval, tolerance: minimumTolerance, options: nil, action)\n"
          "  }\n"
          "}\n";
      MsfSessionOptions mod_opts = sdk_keep;
      mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions src_opts = {.module = "MSingle"};
      session = msf_session_new(&mod_opts);
      msf_session_add_source(session, "sched_a.swift", fa, strlen(fa), &src_opts);
      msf_session_add_source(session, "sched_b.swift", fb, strlen(fb), &src_opts);
      msf_session_add_source(session, "sched_c.swift", fc, strlen(fc), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "single-module Scheduler + DispatchQueue.SchedulerTimeType.Stride passes with 0 errors");
      msf_session_free(session);
    }

    /* Swift 6 language mode — script top-level var isolation */
    {
      const char *src_mut =
          "var counter = 0\n"
          "func bump() { counter += 1 }\n"
          "bump()\n";
      const char *src_read =
          "var counter = 0\n"
          "func get() -> Int { counter }\n"
          "_ = get()\n";
      const char *src_ok =
          "var counter = 0\n"
          "@MainActor func bump() { counter += 1 }\n"
          "counter += 1\n"
          "[1, 2].forEach { counter += $0 }\n"
          "_ = bump\n";
      MsfSessionOptions s6 = sdk_keep;
      s6.flags |= MSF_SESSION_SWIFT_6;
      /* Default Swift 5 mode: no error on script global var */
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "s5_global.swift", src_mut, strlen(src_mut), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "default mode accepts script top-level var mutation");
      msf_session_free(session);

      /* Swift 6 mode: mutation in nonisolated func is an error */
      session = msf_session_new(&s6);
      msf_session_add_source(session, "s6_mut.swift", src_mut, strlen(src_mut), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 1 &&
                msf_session_diagnostic(session, 0)->severity == MSF_ERROR &&
                strstr(msf_session_diagnostic(session, 0)->message,
                       "main actor-isolated var 'counter' can not be mutated from a nonisolated context"),
            "Swift 6 script mode rejects nonisolated mutation of top-level var");
      msf_session_free(session);

      /* Swift 6 mode: read in nonisolated func is an error */
      session = msf_session_new(&s6);
      msf_session_add_source(session, "s6_read.swift", src_read, strlen(src_read), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 1 &&
                msf_session_diagnostic(session, 0)->severity == MSF_ERROR &&
                strstr(msf_session_diagnostic(session, 0)->message,
                       "main actor-isolated var 'counter' can not be referenced from a nonisolated context"),
            "Swift 6 script mode rejects nonisolated reference to top-level var");
      msf_session_free(session);

      /* Swift 6 mode: @MainActor func, top-level code, and top-level non-Sendable closure are allowed */
      session = msf_session_new(&s6);
      msf_session_add_source(session, "s6_ok.swift", src_ok, strlen(src_ok), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Swift 6 script mode allows @MainActor func and top-level access");
      msf_session_free(session);
    }

    /* 4e: Swift 6 vs strict-concurrency in library mode (#MutableGlobalVariable & @Sendable capture) */
    {
      const char *src_lib =
          "public var g = 0\n"
          "public struct S { public static var s = 0 }\n"
          "public nonisolated(unsafe) var ok = 0\n"
          "public func capture() {\n"
          "  var x = 0\n"
          "  let f: @Sendable () -> Void = { x += 1 }\n"
          "  f()\n"
          "}\n";
      MsfSourceOptions lib_src = {.library = true};
      MsfSessionOptions strict_opts = sdk_keep;
      strict_opts.flags |= MSF_SESSION_STRICT_CONCURRENCY;
      session = msf_session_new(&strict_opts);
      msf_session_add_source(session, "lib_strict.swift", src_lib, strlen(src_lib), &lib_src);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 3,
            "strict-concurrency reports 3 warnings on global var, static var, and @Sendable capture");
      bool all_warn = true;
      for (size_t i = 0; i < msf_session_diagnostic_count(session); i++)
        if (msf_session_diagnostic(session, i)->severity != MSF_WARNING)
          all_warn = false;
      check(all_warn, "strict-concurrency diagnostics are warnings");
      msf_session_free(session);

      MsfSessionOptions s6_opts = sdk_keep;
      s6_opts.flags |= MSF_SESSION_SWIFT_6;
      session = msf_session_new(&s6_opts);
      msf_session_add_source(session, "lib_s6.swift", src_lib, strlen(src_lib), &lib_src);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 3,
            "Swift 6 reports 3 errors on global var, static var, and @Sendable capture");
      bool all_err = true;
      for (size_t i = 0; i < msf_session_diagnostic_count(session); i++)
        if (msf_session_diagnostic(session, i)->severity != MSF_ERROR)
          all_err = false;
      check(all_err, "Swift 6 diagnostics are errors");
      msf_session_free(session);
    }

    /* public API contracts (MsfSemaRef.element_index + MsfSemaDecision.target_kind) */
    {
      const char *src_5c =
          "struct Box { var val: Int }\n"
          "func localFn(_ x: Int) -> Int { x }\n"
          "func probe5c() {\n"
          "  let t = (10, \"hi\")\n"
          "  let p: (x: Int, y: String) = (1, \"a\")\n"
          "  let a = t.0\n"
          "  let b = t.1\n"
          "  let c = p.x\n"
          "  let d = p.y\n"
          "  let e = p.1\n"
          "  let box = Box(val: a)\n"
          "  let v = box.val\n"
          "  var arr = [v]\n"
          "  arr.append(localFn(c))\n"
          "  let _ = (b, d, e, a + c)\n"
          "}\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_5c.swift", src_5c, strlen(src_5c), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "probe file typechecks cleanly");
      const MsfFile *file = msf_session_file(session, 0);
      const MsfSemaResult *r = file->bound;
      const MsfLexerToken *toks = file->lexed->toks;

      int pos0 = 0, pos1 = 0, lab_x = 0, lab_y = 0, normal_val = 0;
      bool elem_invariants = true;
      for (size_t i = 0; i < r->nrefs; i++) {
        const MsfSemaRef *ref = &r->refs[i];
        const MsfLexerToken *tok = &toks[ref->token];
        if (ref->element) {
          if (ref->first != 0 || ref->count != 0 || ref->builtin)
            elem_invariants = false;
          if (ref->name == MSF_SEMA_NO_NAME) {
            if (tok->line == 6 && ref->element_index == 0) pos0++;
            else if ((tok->line == 7 || tok->line == 10) && ref->element_index == 1) pos1++;
          } else {
            uint32_t len = 0;
            const uint8_t *nm = msf_names_text(r->names, ref->name, &len);
            if (nm && len == 1 && nm[0] == 'x' && tok->line == 8 && ref->element_index == 0)
              lab_x++;
            else if (nm && len == 1 && nm[0] == 'y' && tok->line == 9 && ref->element_index == 1)
              lab_y++;
          }
        } else {
          if (ref->element_index != 0)
            elem_invariants = false;
          if (tok->line == 12 && ref->name != MSF_SEMA_NO_NAME) {
            uint32_t len = 0;
            const uint8_t *nm = msf_names_text(r->names, ref->name, &len);
            if (nm && len == 3 && !memcmp(nm, "val", 3) && ref->count == 1)
              normal_val++;
          }
        }
      }
      check(elem_invariants, "MsfSemaRef tuple element invariants hold on all refs");
      check(pos0 == 1 && pos1 == 2, "positional tuple refs record MSF_SEMA_NO_NAME and 0-based element_index");
      check(lab_x == 1 && lab_y == 1, "labeled tuple refs preserve label name and 0-based element_index");
      check(normal_val == 1, "normal member ref has element=false and element_index=0");

      bool saw_decl_call = false, saw_decl_init = false, saw_place_call = false;
      bool dec_invariants = true;
      for (size_t i = 0; i < r->ndecisions; i++) {
        const MsfSemaDecision *dec = &r->decisions[i];
        switch (dec->target_kind) {
        case MSF_SEMA_TARGET_NONE:
          if (dec->target != UINT32_MAX || dec->chosen.where != MSF_DECL_NONE)
            dec_invariants = false;
          break;
        case MSF_SEMA_TARGET_DECL:
          if (dec->target >= r->ndecls)
            dec_invariants = false;
          if (dec->initializer)
            saw_decl_init = true;
          else if (dec->call && dec->chosen.where != MSF_DECL_NONE)
            saw_decl_call = true;
          break;
        case MSF_SEMA_TARGET_PLACE:
          if (!msf_sema_is_place(dec->target))
            dec_invariants = false;
          if (dec->call && dec->chosen.where == MSF_DECL_MEMBER)
            saw_place_call = true;
          break;
        case MSF_SEMA_TARGET_OUTSIDE:
          if (dec->target != MSF_SEMA_OUTSIDE || dec->chosen.where != MSF_DECL_NONE)
            dec_invariants = false;
          break;
        default:
          dec_invariants = false;
          break;
        }
      }
      check(dec_invariants, "MsfSemaDecision.target_kind invariants hold on valid program");
      check(saw_decl_call, "local function call produces MSF_SEMA_TARGET_DECL");
      check(saw_decl_init, "implicit struct initializer produces MSF_SEMA_TARGET_DECL");
      check(saw_place_call, "SDK method/operator call produces MSF_SEMA_TARGET_PLACE");
      msf_session_free(session);

      const char *src_none =
          "func takesInt(_ x: Int) -> Int { x }\n"
          "func over(_ x: Int) -> Int { x }\n"
          "func over(_ x: Double) -> Double { x }\n"
          "let _ = takesInt(\"wrong\")\n"
          "let _ = over(\"wrong\")\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_5c_none.swift", src_none, strlen(src_none), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) > 0,
            "mismatched calls report diagnostics");
      const MsfSemaResult *rb = msf_session_file(session, 0)->bound;
      bool saw_target_none = false, saw_recovery_decl = false;
      bool bad_invariants = true;
      for (size_t i = 0; i < rb->ndecisions; i++) {
        const MsfSemaDecision *dec = &rb->decisions[i];
        if (dec->target_kind == MSF_SEMA_TARGET_NONE) {
          if (dec->target != UINT32_MAX || dec->chosen.where != MSF_DECL_NONE)
            bad_invariants = false;
          if (dec->how == MSF_SEMA_DECIDED_NONE || dec->how == MSF_SEMA_UNDECIDED)
            saw_target_none = true;
        } else if (dec->target_kind == MSF_SEMA_TARGET_DECL) {
          if (dec->target >= rb->ndecls)
            bad_invariants = false;
          if (dec->how == MSF_SEMA_DECIDED_RECOVERY)
            saw_recovery_decl = true;
        }
      }
      check(bad_invariants && saw_recovery_decl && saw_target_none,
            "recovery uses MSF_SEMA_TARGET_DECL while unmatched overload uses MSF_SEMA_TARGET_NONE");
      msf_session_free(session);
    }

    /* dynamic TypeParamMap and callee parameters (>16 generic type parameters) */
    {
      const char *src_6a =
          "func wide18<\n"
          "  T0, T1, T2, T3, T4, T5, T6, T7, T8,\n"
          "  T9, T10, T11, T12, T13, T14, T15, T16, T17\n"
          ">(\n"
          "  _ a0: T0, _ a1: T1, _ a2: T2, _ a3: T3, _ a4: T4, _ a5: T5,\n"
          "  _ a6: T6, _ a7: T7, _ a8: T8, _ a9: T9, _ a10: T10, _ a11: T11,\n"
          "  _ a12: T12, _ a13: T13, _ a14: T14, _ a15: T15, _ a16: T16, _ a17: T17\n"
          ") -> (T0, T17) { (a0, a17) }\n"
          "let r18: (Int, String) = wide18(\n"
          "  0, 1, 2, 3, 4, 5, 6, 7, 8,\n"
          "  9, 10, 11, 12, 13, 14, 15, 16, \"end\"\n"
          ")\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6a_wide18.swift", src_6a, strlen(src_6a), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "18-type-parameter generic function typechecks with 0 diagnostics");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      bool saw_wide = false, all_known = false, not_cut = false;
      for (size_t i = 0; i < r->ndecisions; i++) {
        const MsfSemaDecision *dec = &r->decisions[i];
        if (dec->call && dec->nsubs == 18) {
          saw_wide = true;
          not_cut = !dec->cut;
          all_known = true;
          for (uint32_t s = 0; s < dec->nsubs; s++) {
            if (!r->substitutions[dec->subs + s].known)
              all_known = false;
          }
        }
      }
      check(saw_wide && not_cut && all_known,
            "18-type-parameter call records all 18 known substitutions with cut=false");
      msf_session_free(session);
    }

    /* dynamic candidate sets (>128 overloads, both top-level and member) */
    {
      size_t cap = 32768, pos = 0;
      char *src_6b = malloc(cap);
      for (int i = 0; i < 140; i++)
        pos += (size_t)snprintf(src_6b + pos, cap - pos, "struct Tag%d {}\n", i);
      for (int i = 0; i < 140; i++)
        pos += (size_t)snprintf(src_6b + pos, cap - pos,
                                "func pick(_ x: Tag%d) -> %s { %s }\n", i,
                                i == 139 ? "String" : "Int", i == 139 ? "\"last\"" : "0");
      pos += (size_t)snprintf(src_6b + pos, cap - pos, "struct OverBox {\n");
      for (int i = 0; i < 140; i++)
        pos += (size_t)snprintf(src_6b + pos, cap - pos,
                                "  func m(_ x: Tag%d) -> %s { %s }\n", i,
                                i == 139 ? "String" : "Int", i == 139 ? "\"last\"" : "0");
      pos += (size_t)snprintf(src_6b + pos, cap - pos,
                              "}\n"
                              "let r0: Int = pick(Tag0())\n"
                              "let r139: String = pick(Tag139())\n"
                              "let m139: String = OverBox().m(Tag139())\n");
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6b_140.swift", src_6b, pos, NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "140-overload top-level and member calls typecheck with 0 diagnostics");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      int string_decisions = 0;
      for (size_t i = 0; i < r->ndecisions; i++) {
        const MsfSemaDecision *dec = &r->decisions[i];
        if (dec->call && dec->how == MSF_SEMA_DECIDED_ONE &&
            dec->target_kind == MSF_SEMA_TARGET_DECL && msf_sema_ty_is_function(dec->type) && dec->type.nargs == 2) {
          MsfSemaTy ret = r->tyargs[dec->type.args + 1];
          uint32_t len = 0;
          const uint8_t *nm = msf_names_text(r->names, ret.name, &len);
          if (nm && len == 6 && !memcmp(nm, "String", 6))
            string_decisions++;
        }
      }
      check(string_decisions == 2,
            "140th top-level and member overloads resolve beyond old MAX_CANDIDATES=128");
      msf_session_free(session);
      free(src_6b);
    }

    /* dynamic parameter flags (inout & variadic past parameter index 7) */
    {
      const char *src_6c =
          "func pick10(_ a0: Int, _ a1: Int, _ a2: Int, _ a3: Int, _ a4: Int,\n"
          "            _ a5: Int, _ a6: Int, _ a7: Int, _ a8: Int, _ a9: Int) -> Int { a9 }\n"
          "func pick10(_ a0: Int, _ a1: Int, _ a2: Int, _ a3: Int, _ a4: Int,\n"
          "            _ a5: Int, _ a6: Int, _ a7: Int, _ a8: Int, _ a9: inout Int) -> String {\n"
          "  a9 = a0 + a8\n"
          "  return \"inout\"\n"
          "}\n"
          "func wideVar(_ a0: Int, _ a1: Int, _ a2: Int, _ a3: Int, _ a4: Int,\n"
          "             _ a5: Int, _ a6: Int, _ a7: Int, _ a8: Int, _ a9: Int...) -> Int {\n"
          "  a0 + a8 + a9.count\n"
          "}\n"
          "func test6c() -> Int {\n"
          "  var x = 1\n"
          "  let s = pick10(0, 1, 2, 3, 4, 5, 6, 7, 8, &x)\n"
          "  let n: Int = pick10(0, 1, 2, 3, 4, 5, 6, 7, 8, x)\n"
          "  let v = wideVar(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11)\n"
          "  return s.count + n + v\n"
          "}\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6c.swift", src_6c, strlen(src_6c), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "10-param inout overload and variadic call past index 7 pass with 0 diagnostics");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      bool saw_inout_string = false;
      for (size_t i = 0; i < r->ndecisions; i++) {
        const MsfSemaDecision *dec = &r->decisions[i];
        if (dec->call && dec->how == MSF_SEMA_DECIDED_ONE && dec->nparams == 10 &&
            (r->call_params[dec->params + 9].flags & MSF_SEMA_PARAM_INOUT)) {
          saw_inout_string = true;
        }
      }
      check(saw_inout_string,
            "&x at param index 9 selects inout overload over plain Int overload");
      msf_session_free(session);
    }

    /* no SC_MAX_ARGS limit (16-tuple, 10-param fn type + inout, 10-arg generic, 260-tuple) */
    {
      const char *src_6d_ok =
          "struct Ten<T0, T1, T2, T3, T4, T5, T6, T7, T8, T9> {\n"
          "  var first: T0\n"
          "  var last: T9\n"
          "}\n"
          "typealias U16 = (UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8,\n"
          "                 UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8, UInt8)\n"
          "func takeWideFn(_ f: (Int, Int, Int, Int, Int, Int, Int, Int, Int, inout Int) -> String) -> String {\n"
          "  var x = 9\n"
          "  return f(0, 1, 2, 3, 4, 5, 6, 7, 8, &x)\n"
          "}\n"
          "func test6d(u: U16) -> String {\n"
          "  let b15: UInt8 = u.15\n"
          "  let t16 = (b15, b15, b15, b15, b15, b15, b15, b15,\n"
          "             b15, b15, b15, b15, b15, b15, b15, b15)\n"
          "  let t9 = (0, 1, 2, 3, 4, 5, 6, 7, \"nine\")\n"
          "  let (_, _, _, _, _, _, _, _, lastStr) = t9\n"
          "  let g = Ten<Int, Int, Int, Int, Int, Int, Int, Int, Int, String>(first: Int(t16.15), last: lastStr)\n"
          "  let fn: (Int, Int, Int, Int, Int, Int, Int, Int, Int, inout Int) -> String = {\n"
          "    (_, _, _, _, _, _, _, _, _, a9) in a9 += 1; return g.last\n"
          "  }\n"
          "  return takeWideFn(fn)\n"
          "}\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6d_ok.swift", src_6d_ok, strlen(src_6d_ok), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "16-tuple, 9-tuple destructuring, 10-arg generic, and 10-param inout fn type pass");
      const MsfSemaResult *r = msf_session_file(session, 0)->bound;
      bool saw_u16_tuple = false, saw_ten_generic = false, saw_wide_fn = false;
      for (size_t i = 0; i < r->nexpr_tys; i++) {
        MsfSemaTy ty = r->expr_tys[i];
        if (ty.kind == MSF_SEMA_TY_TUPLE && ty.nargs == 16)
          saw_u16_tuple = true;
        if (ty.kind == MSF_SEMA_TY_NOMINAL && ty.nargs == 10)
          saw_ten_generic = true;
        if (ty.kind == MSF_SEMA_TY_FUNCTION && ty.nargs == 11 &&
            (r->tyargs[ty.args + 9].param_flags & MSF_SEMA_TY_PARAM_MARKED))
          saw_wide_fn = true;
      }
      check(saw_u16_tuple && saw_ten_generic && saw_wide_fn,
            "exported types preserve 16-tuple, 10-arg generic, and 10-param fn inout flag");
      msf_session_free(session);

      /* Passing a 10-param plain fn where 10-param inout-at-index-9 fn is expected must diagnose! */
      const char *src_6d_bad =
          "func takeWideInout(_ f: (Int, Int, Int, Int, Int, Int, Int, Int, Int, inout Int) -> Int) {}\n"
          "func bad6d(_ plain: (Int, Int, Int, Int, Int, Int, Int, Int, Int, Int) -> Int) {\n"
          "  takeWideInout(plain)\n"
          "}\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6d_bad.swift", src_6d_bad, strlen(src_6d_bad), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) > 0,
            "marks_differ diagnoses inout mismatch at param index 9 on 10-param fn types");
      msf_session_free(session);

      /* 260-element tuple! */
      size_t cap = 16384, pos = 0;
      char *src_260 = malloc(cap);
      pos += (size_t)snprintf(src_260 + pos, cap - pos, "let bigTuple = (");
      for (int i = 0; i < 260; i++)
        pos += (size_t)snprintf(src_260 + pos, cap - pos, "%s%s", i ? ", " : "",
                                i == 259 ? "\"end\"" : "0");
      pos += (size_t)snprintf(src_260 + pos, cap - pos, ")\nlet lastElem: String = bigTuple.259\n");
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6d_260.swift", src_260, pos, NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "260-element tuple and .259 member access typecheck with 0 diagnostics");
      const MsfSemaResult *r260 = msf_session_file(session, 0)->bound;
      bool saw_260 = false;
      for (size_t i = 0; i < r260->nexpr_tys; i++) {
        if (r260->expr_tys[i].kind == MSF_SEMA_TY_TUPLE &&
            r260->expr_tys[i].nargs == 260)
          saw_260 = true;
      }
      check(saw_260, "260-element tuple exports MsfSemaTy.nargs == 260");
      msf_session_free(session);
      free(src_260);
    }

    /* 4k: no MAX_CALL_ARGS=32 limit (40-arg call, 40-field memberwise init, 40-stmt
       @resultBuilder block, 40-param closure, and 70-param missing-arg diag past uint64_t mask) */
    {
      size_t cap = 32768, pos = 0;
      char *src = malloc(cap);
      /* 40-parameter function (labeled + default at 38 + variadic at 39) */
      pos += (size_t)snprintf(src + pos, cap - pos, "func wideCall40(");
      for (int i = 0; i < 40; i++) {
        if (i == 38)
          pos += (size_t)snprintf(src + pos, cap - pos, ", p38: Int = 38");
        else if (i == 39)
          pos += (size_t)snprintf(src + pos, cap - pos, ", p39: String...");
        else
          pos += (size_t)snprintf(src + pos, cap - pos, "%sp%d: Int", i ? ", " : "", i);
      }
      pos += (size_t)snprintf(src + pos, cap - pos, ") -> String { p39.first ?? \"\" }\n");

      /* 40-field struct with default values (memberwise init past MAX_CALL_ARGS=32) */
      pos += (size_t)snprintf(src + pos, cap - pos, "struct Big40 {\n");
      for (int i = 0; i < 40; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "  var f%d: Int = %d\n", i, i);
      pos += (size_t)snprintf(src + pos, cap - pos, "}\n");

      /* @resultBuilder block with 40 statements */
      pos += (size_t)snprintf(
          src + pos, cap - pos,
          "@resultBuilder struct SumBuilder {\n"
          "  static func buildBlock(_ parts: Int...) -> Int { parts.count }\n"
          "}\n"
          "@SumBuilder func build40() -> Int {\n");
      for (int i = 0; i < 40; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "  %d\n", i);
      pos += (size_t)snprintf(src + pos, cap - pos, "}\n");

      /* Calls exercising all four */
      pos += (size_t)snprintf(src + pos, cap - pos, "func test6e() -> Int {\n  let s: String = wideCall40(");
      for (int i = 0; i < 38; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "%sp%d: %d", i ? ", " : "", i, i);
      pos += (size_t)snprintf(src + pos, cap - pos, ", p39: \"a\", \"b\", \"c\")\n");
      pos += (size_t)snprintf(src + pos, cap - pos, "  let bDefault = Big40()\n  let bFull = Big40(");
      for (int i = 0; i < 40; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "%sf%d: %d", i ? ", " : "", i, i);
      pos += (size_t)snprintf(src + pos, cap - pos, ")\n");
      /* 40-parameter closure */
      pos += (size_t)snprintf(src + pos, cap - pos, "  let cl = { (");
      for (int i = 0; i < 40; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "%sa%d: Int", i ? ", " : "", i);
      pos += (size_t)snprintf(src + pos, cap - pos, ") -> Int in a0 + a39 }\n");
      pos += (size_t)snprintf(src + pos, cap - pos, "  let clRes: Int = cl(");
      for (int i = 0; i < 40; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "%s%d", i ? ", " : "", i);
      pos += (size_t)snprintf(src + pos, cap - pos, ")\n");
      pos += (size_t)snprintf(src + pos, cap - pos,
                              "  return s.count + bDefault.f39 + bFull.f39 + build40() + clRes\n}\n");

      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6e_ok.swift", src, pos, NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "40-arg call, 40-field memberwise init, 40-stmt builder, and 40-param closure pass");
      const MsfSemaResult *r6e = msf_session_file(session, 0)->bound;
      bool saw_wide40 = false, saw_big40_default = false, saw_big40_full = false, saw_builder40 = false;
      bool any_cut = false;
      for (size_t i = 0; i < r6e->ndecisions; i++) {
        const MsfSemaDecision *dec = &r6e->decisions[i];
        if (dec->cut)
          any_cut = true;
        if (dec->call && dec->how == MSF_SEMA_DECIDED_ONE && !dec->initializer &&
            dec->nparams == 40 && dec->nargs == 41)
          saw_wide40 = true;
        if (dec->call && dec->how == MSF_SEMA_DECIDED_ONE && dec->initializer &&
            dec->nparams == 40 && dec->nargs == 0)
          saw_big40_default = true;
        if (dec->call && dec->how == MSF_SEMA_DECIDED_ONE && dec->initializer &&
            dec->nparams == 40 && dec->nargs == 40)
          saw_big40_full = true;
        if (dec->call && dec->how == MSF_SEMA_DECIDED_ONE && !dec->initializer &&
            dec->nparams == 1 && dec->nargs == 40)
          saw_builder40 = true;
      }
      check(!any_cut && saw_wide40 && saw_big40_default && saw_big40_full && saw_builder40,
            "decisions record all 40/41 args and 40 params with cut=false");
      msf_session_free(session);

      /* 70-parameter function missing labeled param #68 */
      pos = 0;
      pos += (size_t)snprintf(src + pos, cap - pos, "func wide70(");
      for (int i = 0; i < 70; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "%sp%d: Int", i ? ", " : "", i);
      pos += (size_t)snprintf(src + pos, cap - pos, ") {}\nfunc bad70() {\n  wide70(");
      for (int i = 0; i < 70; i++) {
        if (i == 68)
          continue;
        pos += (size_t)snprintf(src + pos, cap - pos, "%sp%d: %d", i ? ", " : "", i, i);
      }
      pos += (size_t)snprintf(src + pos, cap - pos, ")\n}\n");
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6e_bad70.swift", src, pos, NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 1,
            "70-param missing argument at index 68 diagnoses cleanly past 64-bit mask");
      msf_session_free(session);
      free(src);
    }

    /* 4l: dynamic keypath parts (>16), literals_together (>16), joined values (>64) */
    {
      size_t cap = 16384, pos = 0;
      char *src = malloc(cap);
      /* 20-member keypath chain*/
      pos += (size_t)snprintf(
          src + pos, cap - pos,
          "struct ChainNode { var next: ChainNode { self }; var leaf: String { \"ok\" } }\n"
          "let kp20: KeyPath<ChainNode, String> = \\ChainNode");
      for (int i = 0; i < 19; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, ".next");
      pos += (size_t)snprintf(src + pos, cap - pos, ".leaf\n");

      /* 25 numeric literals with a Double at index 24 */
      pos += (size_t)snprintf(src + pos, cap - pos, "let nums25 = [");
      for (int i = 0; i < 24; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "%d, ", i);
      pos += (size_t)snprintf(src + pos, cap - pos, "24.5]\nlet firstNum: Double = nums25[0]\n");

      /* 70-element mixed array literal into [Any] */
      pos += (size_t)snprintf(src + pos, cap - pos, "let mixed70: [Any] = [");
      for (int i = 0; i < 69; i++)
        pos += (size_t)snprintf(src + pos, cap - pos, "%d, ", i);
      pos += (size_t)snprintf(src + pos, cap - pos, "\"tail\"]\n");

      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "api_6f.swift", src, pos, NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "20-member keypath, 25-literal Double array, and 70-element [Any] pass");
      msf_session_free(session);
      free(src);
    }

    /* 4m: Cross-file qualified outer type arguments preserved in summaries
       (`Optional<Wrapped>.Publisher.Output?` -> `Wrapped?`) */
    {
      const char *f1 =
          "extension Optional {\n"
          "  public struct Publisher {\n"
          "    public typealias Output = Wrapped\n"
          "    public let output: Optional<Wrapped>.Publisher.Output?\n"
          "    public init(_ output: Optional<Wrapped>.Publisher.Output?) { self.output = output }\n"
          "  }\n"
          "}\n";
      const char *f2 =
          "extension Optional.Publisher {\n"
          "  public func peek() -> Wrapped? { return self.output }\n"
          "}\n";
      MsfSessionOptions mod_opts = sdk_keep;
      mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions src_opts = {.module = "OptPubMod"};
      session = msf_session_new(&mod_opts);
      msf_session_add_source(session, "opt_pub_decl.swift", f1, strlen(f1), &src_opts);
      msf_session_add_source(session, "opt_pub_ext.swift", f2, strlen(f2), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Cross-file Optional<Wrapped>.Publisher.Output? typechecks with 0 diagnostics");
      const MsfFile *ext_file = msf_session_file(session, 1);
      bool saw_wrapped_opt = false;
      bool saw_unexpanded = false;
      for (size_t i = 0; ext_file && i < ext_file->bound->nexpr_tys; i++) {
        MsfSemaTy t = ext_file->bound->expr_tys[i];
        if (t.kind == MSF_SEMA_TY_NONE)
          continue;
        uint32_t opt_d = 0;
        MsfSemaTy core = msf_sema_ty_peel_optionals(ext_file->bound->tyargs, t, &opt_d, NULL);
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(ext_file->bound->names, core.name, &len);
        if (name && len == 7 && memcmp(name, "Wrapped", 7) == 0 && opt_d == 1)
          saw_wrapped_opt = true;
        if (name && len == 25 && memcmp(name, "Optional.Publisher.Output", 25) == 0)
          saw_unexpanded = true;
      }
      check(saw_wrapped_opt && !saw_unexpanded,
            "Cross-file self.output resolves to Wrapped? instead of Optional.Publisher.Output?");
      msf_session_free(session);
    }

    /* 4n: Written generic typealias instantiated inside generic class & extension
       (`typealias Manager = ManagedBufferPointer<Int, Element>; Manager(...).header`) */
    {
      const char *src =
          "public final class MyBuf<Element> { typealias Manager = ManagedBufferPointer<Int, Element> }\n"
          "extension MyBuf { public var count: Int { return Manager(unsafeBufferObject: self).header } }\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "managed_alias.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Written generic typealias Manager(unsafeBufferObject: self).header typechecks cleanly");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_header_ref = false;
      for (size_t i = 0; f && i < f->bound->nrefs; i++) {
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(f->bound->names, f->bound->refs[i].name, &len);
        if (name && len == 6 && memcmp(name, "header", 6) == 0 && f->bound->refs[i].count == 1)
          saw_header_ref = true;
      }
      check(saw_header_ref, "Manager(...).header resolves to ManagedBufferPointer.header ref");
      msf_session_free(session);
    }

    /* 4o: Covariant return upcast waits for contravariant function parameter constraint
       (`sortArr(a, { takeObj($0, $1) }) -> [Any]` infers `Array<NSObj>`, not `Array<Any>`) */
    {
      const char *src =
          "class NSObj {}\n"
          "func takeObj(_ x: NSObj, _ y: NSObj) -> Bool { true }\n"
          "func takeAny(_ x: Any, _ y: Any) -> Bool { true }\n"
          "func sortArr<T>(_ a: [T], _ cmp: (T, T) -> Bool) -> [T] { a }\n"
          "func f1(_ a: [NSObj]) -> [Any] { return sortArr(a, { takeObj($0, $1) }) }\n"
          "func f2(_ a: [NSObj]) -> [Any] { return sortArr(a, { takeAny($0, $1) }) }\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "ret_generic_var.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Covariant return upcast with closure comparator typechecks with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool f1_is_nsobj = false, f2_is_any = false;
      for (uint32_t i = 0; f && i < f->parsed->nnodes && i < f->bound->nexpr_tys; i++) {
        MsfSemaTy t = f->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_NOMINAL || t.nargs != 1)
          continue;
        uint32_t line = f->lexed->toks[f->parsed->nodes[i].first].line;
        uint32_t col = f->lexed->toks[f->parsed->nodes[i].first].col;
        uint32_t nlen = 0, alen = 0;
        const uint8_t *tname = msf_names_text(f->bound->names, t.name, &nlen);
        const uint8_t *aname = msf_names_text(f->bound->names, f->bound->tyargs[t.args].name, &alen);
        if (!tname || nlen != 5 || memcmp(tname, "Array", 5) != 0 || !aname)
          continue;
        if (line == 5 && col == 41 && alen == 5 && memcmp(aname, "NSObj", 5) == 0)
          f1_is_nsobj = true;
        if (line == 6 && col == 41 && alen == 3 && memcmp(aname, "Any", 3) == 0)
          f2_is_any = true;
      }
      check(f1_is_nsobj && f2_is_any,
            "f1 call infers Array<NSObj> while f2 call infers Array<Any>");
      msf_session_free(session);
    }

    /* 4p: Terminal implicit member call in optional place keeps wrapped type (`E`, not `E?`),
       and inherited bounded type parameter `Down? != nil` picks `_OptionalNilComparisonType` */
    {
      const char *src =
          "enum E { case a; case b(Int) }\n"
          "func take(_ e: E?) {}\n"
          "func f() -> E? { take(.b(1)); let _: E? = .b(1); return .b(1) }\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "opt_implicit.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Implicit member calls in optional places typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      int non_opt_e = 0, opt_e = 0;
      for (uint32_t i = 0; f && i < f->parsed->nnodes && i < f->bound->nexpr_tys; i++) {
        MsfSemaTy t = f->bound->expr_tys[i];
        uint32_t opt_d = 0;
        MsfSemaTy core = msf_sema_ty_peel_optionals(f->bound->tyargs, t, &opt_d, NULL);
        if (core.kind != MSF_SEMA_TY_NOMINAL)
          continue;
        uint32_t line = f->lexed->toks[f->parsed->nodes[i].first].line;
        uint32_t col = f->lexed->toks[f->parsed->nodes[i].first].col;
        uint32_t nlen = 0;
        const uint8_t *tname = msf_names_text(f->bound->names, core.name, &nlen);
        if (line == 3 && (col == 23 || col == 43 || col == 57) && tname && nlen == 1 &&
            tname[0] == 'E') {
          if (opt_d == 0)
            non_opt_e++;
          else
            opt_e++;
        }
      }
      check(non_opt_e == 3 && opt_e == 0,
            "Implicit member calls in optional places type as E rather than E?");
      msf_session_free(session);

      const char *f1 =
          "public protocol SubP { associatedtype Input }\n"
          "class AggP<Down: SubP> { var downstream: Down? }\n";
      const char *f2 =
          "class Sub1P<Down: SubP>: AggP<Down> {\n"
          "  func g() -> Bool { downstream != nil }\n"
          "}\n";
      MsfSessionOptions mod_opts = sdk_keep;
      mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions src_opts = {.module = "NilCmpMod"};
      session = msf_session_new(&mod_opts);
      msf_session_add_source(session, "nil_cmp_1.swift", f1, strlen(f1), &src_opts);
      msf_session_add_source(session, "nil_cmp_2.swift", f2, strlen(f2), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Cross-file inherited bounded generic optional != nil typechecks cleanly");
      const MsfFile *f2_out = msf_session_file(session, 1);
      bool saw_nil_cmp = false;
      for (size_t i = 0; f2_out && i < f2_out->bound->nexpr_tys; i++) {
        MsfSemaTy t = f2_out->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_NOMINAL)
          continue;
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(f2_out->bound->names, t.name, &len);
        if (name && len == 26 && memcmp(name, "_OptionalNilComparisonType", 26) == 0)
          saw_nil_cmp = true;
      }
      check(saw_nil_cmp,
            "Inherited bounded generic optional != nil types nil as _OptionalNilComparisonType");
      msf_session_free(session);
    }

    /* 4q. Plain module typealias in place (`TimeInterval` -> `Double`) and nested/generic tuple
       typealiases (`InlineBuf.Buffer`, `PairBox<Int>.Pair`) expand canonically across summaries
       and file bindings. */
    {
      const char *a1 =
          "public typealias MyInterval = Double\n"
          "public struct MyDate { public init(since1970: MyInterval) {} }\n"
          "public struct InlineBuf {\n"
          "  public typealias Buffer = (UInt8, UInt8, UInt8, UInt8)\n"
          "  public var bytes: Buffer\n"
          "  public func take(_ rows: [[Buffer]]) {}\n"
          "  public func run() { take([[bytes]]) }\n"
          "}\n";
      const char *a2 =
          "func use(_ d: InlineBuf) -> (UInt8, UInt8, UInt8, UInt8) {\n"
          "  _ = MyDate(since1970: 42)\n"
          "  return d.bytes\n"
          "}\n"
          "struct PairBox<T> {\n"
          "  typealias Pair = (T, T)\n"
          "  func make(_ t: T) -> Pair { (t, t) }\n"
          "}\n"
          "let _ = PairBox<Int>().make(1)\n";
      MsfSessionOptions mod_opts = sdk_keep;
      mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions src_opts = {.module = "AliasMod"};
      MsfSession *session = msf_session_new(&mod_opts);
      msf_session_add_source(session, "alias_mod_1.swift", a1, strlen(a1), &src_opts);
      msf_session_add_source(session, "alias_mod_2.swift", a2, strlen(a2), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Plain module alias and nested/generic tuple aliases typecheck with 0 diagnostics");
      const MsfFile *f2 = msf_session_file(session, 1);
      bool saw_double_lit = false, saw_buf_tuple = false, saw_pair_tuple = false;
      for (size_t i = 0; f2 && i < f2->bound->nexpr_tys; i++) {
        MsfSemaTy t = f2->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_NOMINAL && t.kind != MSF_SEMA_TY_TUPLE)
          continue;
        uint32_t first = f2->parsed->nodes[i].first;
        uint32_t line = f2->lexed->toks[first].line;
        if (line == 2 && t.kind == MSF_SEMA_TY_NOMINAL && !t.nargs) {
          uint32_t len = 0;
          const uint8_t *name = msf_names_text(f2->bound->names, t.name, &len);
          if (name && len == 6 && memcmp(name, "Double", 6) == 0)
            saw_double_lit = true;
        } else if (line == 3 && t.kind == MSF_SEMA_TY_TUPLE && t.nargs == 4) {
          saw_buf_tuple = true;
        } else if (line == 9 && t.kind == MSF_SEMA_TY_TUPLE && t.nargs == 2) {
          saw_pair_tuple = true;
        }
      }
      check(saw_double_lit && saw_buf_tuple && saw_pair_tuple,
            "Plain module alias resolves literal to Double and tuple aliases resolve to tuples");
      msf_session_free(session);
    }

    /* 4r. Declarations inside closures in expression statements (`_ = xs.map { let y = $0; ... }`)
       are typed after their enclosing closure sets closure_t, so $0 and y both get Int. */
    {
      const char *src =
          "let xs = [1, 2, 3]\n"
          "_ = xs.map { let y = $0; return y + 1 }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "closure_decl_order.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Declaration using $0 inside statement-position closure typechecks cleanly");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_dollar0 = false, saw_y = false;
      for (size_t i = 0; f && i < f->bound->nexpr_tys; i++) {
        MsfSemaTy t = f->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_NOMINAL || t.nargs)
          continue;
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(f->bound->names, t.name, &len);
        if (!name || len != 3 || memcmp(name, "Int", 3) != 0)
          continue;
        uint32_t first = f->parsed->nodes[i].first;
        uint32_t line = f->lexed->toks[first].line;
        uint32_t col = f->lexed->toks[first].col;
        if (line == 2 && col == 22)
          saw_dollar0 = true;
        if (line == 2 && col == 33)
          saw_y = true;
      }
      check(saw_dollar0 && saw_y, "$0 and y inside _ = xs.map { let y = $0; return y + 1 } type as Int");
      msf_session_free(session);
    }

    /* 4s. Compound assignment through optional chain (`a?.b += 1`) and typed-throws implicit
       member (`throw .x` in `throws(E)` and `catch { throw .x }`). */
    {
      const char *src =
          "struct A { var b: Int = 0 }\n"
          "var a: A? = A()\n"
          "let _ = (a?.b += 1)\n"
          "enum E: Error { case x }\n"
          "enum Other: Error { case y }\n"
          "func f() throws(E) -> Int { throw .x }\n"
          "func g() throws(E) -> Int { do { throw Other.y } catch { throw .x } }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "chain_op_typed_throw.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Compound assign through optional chain and typed-throws throw .x typecheck cleanly");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_plus_eq = false;
      int throw_x_hits = 0;
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        MsfSemaDecision d = f->bound->decisions[i];
        if (d.how != MSF_SEMA_DECIDED_ONE || d.target_kind == MSF_SEMA_TARGET_NONE)
          continue;
        MsfLexerToken tok = f->lexed->toks[d.token];
        if (tok.line == 3 && tok.len == 2 && memcmp(src + tok.pos, "+=", 2) == 0 &&
            d.target_kind == MSF_SEMA_TARGET_PLACE)
          saw_plus_eq = true;
        if ((tok.line == 6 || tok.line == 7) && tok.len == 1 && src[tok.pos] == 'x' &&
            d.target_kind == MSF_SEMA_TARGET_DECL)
          throw_x_hits++;
      }
      check(saw_plus_eq && throw_x_hits == 2,
            "a?.b += 1 resolves += to Swift.Int.+= and both throw .x resolve to E.x");
      msf_session_free(session);
    }

    /* 4t. Transparent through-expressions (`try`, `try?`, `await`) are typed both standalone
       and in expected places, and `try?` preserves its Optional type in expected places. */
    {
      const char *ok_src =
          "@discardableResult func f() throws -> Int { 1 }\n"
          "@discardableResult func f2() async -> Int { 1 }\n"
          "func g1() throws -> Int { return try f() }\n"
          "func g2() -> Int? { return try? f() }\n"
          "func g3() throws { try f() }\n"
          "func g4() async -> Int { return await f2() }\n"
          "func g5() async { await f2() }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "through_expr_ok.swift", ok_src, strlen(ok_src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Standalone and returned try/try?/await expressions typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_ret_try = false, saw_ret_tryq = false, saw_stmt_try = false;
      bool saw_ret_await = false, saw_stmt_await = false;
      for (size_t i = 0; f && i < f->bound->nexpr_tys; i++) {
        MsfSemaTy t = f->bound->expr_tys[i];
        uint32_t opt_d = 0;
        MsfSemaTy core = msf_sema_ty_peel_optionals(f->bound->tyargs, t, &opt_d, NULL);
        if (core.kind != MSF_SEMA_TY_NOMINAL || core.nargs)
          continue;
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(f->bound->names, core.name, &len);
        if (!name || len != 3 || memcmp(name, "Int", 3) != 0)
          continue;
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[i].first];
        if (tok.line == 3 && tok.col == 34 && opt_d == 0)
          saw_ret_try = true;
        if (tok.line == 4 && tok.col == 28 && opt_d == 1)
          saw_ret_tryq = true;
        if (tok.line == 5 && tok.col == 20 && opt_d == 0)
          saw_stmt_try = true;
        if (tok.line == 6 && tok.col == 33 && opt_d == 0)
          saw_ret_await = true;
        if (tok.line == 7 && tok.col == 19 && opt_d == 0)
          saw_stmt_await = true;
      }
      check(saw_ret_try && saw_ret_tryq && saw_stmt_try && saw_ret_await && saw_stmt_await,
            "Outer Try/Try?/Await nodes record Int / Int? expression types");
      msf_session_free(session);

      const char *bad_src =
          "func f() throws -> Int { 1 }\n"
          "func bad1() -> Int { return try? f() }\n"
          "func bad2() { let _: Int = try? f() }\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "through_expr_bad.swift", bad_src, strlen(bad_src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 2,
            "try? in non-optional return and binding places reports 2 diagnostics");
      msf_session_free(session);
    }

    /* 4u. `super` and `super.init()` resolve when the superclass is declared in another file
       of the module (not visible during pass-1 summaries). */
    {
      const char *base_src =
          "open class BaseObj {\n"
          "  public init() {}\n"
          "  open func tag() -> Int { 1 }\n"
          "}\n";
      const char *sub_src =
          "open class SubObj: BaseObj {\n"
          "  public override init() { super.init() }\n"
          "  open override func tag() -> Int { super.tag() }\n"
          "}\n";
      MsfSessionOptions mod_opts = sdk_keep;
      mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions src_opts = {.module = "SuperMod"};
      MsfSession *session = msf_session_new(&mod_opts);
      msf_session_add_source(session, "super_base.swift", base_src, strlen(base_src), &src_opts);
      msf_session_add_source(session, "super_sub.swift", sub_src, strlen(sub_src), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Cross-file subclass super.init() and super.tag() typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 1);
      bool saw_super_init = false, saw_super_tag = false;
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        MsfSemaDecision d = f->bound->decisions[i];
        if (d.how != MSF_SEMA_DECIDED_ONE || d.target_kind != MSF_SEMA_TARGET_PLACE)
          continue;
        MsfLexerToken tok = f->lexed->toks[d.token];
        if (tok.line == 2 && tok.len == 4 && memcmp(sub_src + tok.pos, "init", 4) == 0)
          saw_super_init = true;
        if (tok.line == 3 && tok.len == 3 && memcmp(sub_src + tok.pos, "tag", 3) == 0)
          saw_super_tag = true;
      }
      check(saw_super_init && saw_super_tag,
            "Cross-file super.init() and super.tag() resolve to BaseObj members");
      msf_session_free(session);
    }

    /* 4v. Enum raw-value literals expect the nearest enclosing enum's raw type (`UInt8`,
       `Character`, `Double`, nested enum's own raw type `UInt16` vs outer `Int32`). */
    {
      const char *src =
          "enum E8: UInt8 { case a = 3 }\n"
          "enum EC: Character { case c = \"a\" }\n"
          "enum ED: Double { case d = 2 }\n"
          "enum Outer: Int32 {\n"
          "  enum Inner: UInt16 { case k = 5 }\n"
          "  case m = 9\n"
          "}\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "enum_raw_values.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Raw-valued enums typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_u8 = false, saw_char = false, saw_dbl = false, saw_u16 = false, saw_i32 = false;
      for (size_t i = 0; f && i < f->bound->nexpr_tys; i++) {
        MsfSemaTy t = f->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_NOMINAL || t.nargs)
          continue;
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(f->bound->names, t.name, &len);
        if (!name)
          continue;
        uint32_t line = f->lexed->toks[f->parsed->nodes[i].first].line;
        if (line == 1 && len == 5 && memcmp(name, "UInt8", 5) == 0)
          saw_u8 = true;
        if (line == 2 && len == 9 && memcmp(name, "Character", 9) == 0)
          saw_char = true;
        if (line == 3 && len == 6 && memcmp(name, "Double", 6) == 0)
          saw_dbl = true;
        if (line == 5 && len == 6 && memcmp(name, "UInt16", 6) == 0)
          saw_u16 = true;
        if (line == 6 && len == 5 && memcmp(name, "Int32", 5) == 0)
          saw_i32 = true;
      }
      check(saw_u8 && saw_char && saw_dbl && saw_u16 && saw_i32,
            "Enum raw-value literals resolve to UInt8, Character, Double, UInt16, and Int32");
      msf_session_free(session);
    }

    /* 4w. Cross-file payloadless enum preserves implied Equatable/Hashable conformance so
       `k != .b` resolves across files and `msf_sema_conforms` reports YES (while a cross-file
       payloaded enum does not). */
    {
      const char *e1 =
          "enum PlainKind { case a, b }\n"
          "enum PayloadKind { case a(Int), b }\n";
      const char *e2 =
          "func isNotB(_ k: PlainKind) -> Bool {\n"
          "  let flag = k != .b\n"
          "  return flag\n"
          "}\n";
      MsfSessionOptions mod_opts = sdk_keep;
      mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions src_opts = {.module = "ImpliedEnumMod"};
      MsfSession *session = msf_session_new(&mod_opts);
      msf_session_add_source(session, "implied_enum_1.swift", e1, strlen(e1), &src_opts);
      msf_session_add_source(session, "implied_enum_2.swift", e2, strlen(e2), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Cross-file payloadless enum != .b typechecks with 0 diagnostics");
      const MsfFile *f2 = msf_session_file(session, 1);
      bool saw_flag_bool = false, saw_dot_b = false;
      for (size_t i = 0; f2 && i < f2->bound->nexpr_tys; i++) {
        MsfSemaTy t = f2->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_NOMINAL || t.nargs)
          continue;
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(f2->bound->names, t.name, &len);
        if (!name)
          continue;
        MsfLexerToken tok = f2->lexed->toks[f2->parsed->nodes[i].first];
        if (tok.line == 2 && tok.col == 19 && len == 9 && memcmp(name, "PlainKind", 9) == 0)
          saw_dot_b = true;
        if (tok.line == 3 && tok.col == 10 && len == 4 && memcmp(name, "Bool", 4) == 0)
          saw_flag_bool = true;
      }
      check(saw_dot_b && saw_flag_bool,
            "Cross-file k != .b resolves .b to PlainKind and flag to Bool");
      msf_session_free(session);
    }

    /* 4x. Multi-statement Void closure passed to generic `sync<T>(_ body: () throws -> T) -> T`
       infers T = () instead of waiting forever on its own unified conversion constraint. */
    {
      const char *src =
          "struct SyncQ {\n"
          "  func sync<T>(execute work: () throws -> T) rethrows -> T { try work() }\n"
          "}\n"
          "func run(_ q: SyncQ) -> Int {\n"
          "  var a = 0; var b = 0\n"
          "  q.sync { a = 1; b = 2 }\n"
          "  return a + b\n"
          "}\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "closure_void_generic.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Multi-statement Void closure in generic sync<T> typechecks with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_void_call = false;
      for (size_t i = 0; f && i < f->bound->nexpr_tys; i++) {
        MsfSemaTy t = f->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_TUPLE || t.nargs != 0)
          continue;
        MsfLexerToken first = f->lexed->toks[f->parsed->nodes[i].first];
        MsfLexerToken last = f->lexed->toks[f->parsed->nodes[i].end - 1];
        if (first.line == 6 && first.col == 3 && last.col == 25)
          saw_void_call = true;
      }
      check(saw_void_call, "q.sync { a = 1; b = 2 } resolves call expression type to ()");
      msf_session_free(session);
    }

    /* 4y. Keyword implicit member (`.default`) resolves via member_name_leaf, and optional enum
       pattern (`if case .character(let ch)? = b`) binds its payload variable `ch` to Character. */
    {
      const char *src =
          "struct Mode { static var `default`: Mode { Mode() } }\n"
          "func pick() -> Mode { return .default }\n"
          "enum Boundary { case character(Character) }\n"
          "func firstChar(_ b: Boundary?) -> Character? {\n"
          "  if case .character(let ch)? = b { return ch }\n"
          "  return nil\n"
          "}\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "implicit_kw_opt_case.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Keyword implicit member .default and optional enum pattern payload typecheck cleanly");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_default = false, saw_ch = false;
      for (size_t i = 0; f && i < f->bound->nexpr_tys; i++) {
        MsfSemaTy t = f->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_NOMINAL || t.nargs)
          continue;
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(f->bound->names, t.name, &len);
        if (!name)
          continue;
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[i].first];
        if (tok.line == 2 && tok.col == 30 && len == 4 && memcmp(name, "Mode", 4) == 0)
          saw_default = true;
        if (tok.line == 5 && tok.col == 44 && len == 9 && memcmp(name, "Character", 9) == 0)
          saw_ch = true;
      }
      check(saw_default && saw_ch,
            ".default resolves to Mode and ch in .character(let ch)? resolves to Character");
      msf_session_free(session);
    }

    /* 4z. Same-named instance and static methods resolve to distinct declarations regardless of
       declaration order, while uncalled curried references keep working. */
    {
      const char *src =
          "struct S {\n"
          "  func f() -> Int { 1 }\n"
          "  static func f() -> Int { 2 }\n"
          "}\n"
          "struct R {\n"
          "  static func f() -> Int { 2 }\n"
          "  func f() -> Int { 1 }\n"
          "}\n"
          "let a = S().f()\n"
          "let b = S.f()\n"
          "let c: (S) -> () -> Int = S.f\n"
          "let d: () -> Int = S.f\n"
          "let e = S.f\n"
          "let g = R().f()\n"
          "let h = R.f()\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "instance_static_overload.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Instance and static same-named methods typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      uint32_t s_inst = UINT32_MAX, s_stat = UINT32_MAX, r_stat = UINT32_MAX, r_inst = UINT32_MAX;
      for (size_t d = 0; f && d < f->bound->ndecls; d++) {
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[f->bound->decls[d].node].first];
        if (tok.line == 2 && tok.col == 8) s_inst = (uint32_t)d;
        if (tok.line == 3 && tok.col == 15) s_stat = (uint32_t)d;
        if (tok.line == 6 && tok.col == 15) r_stat = (uint32_t)d;
        if (tok.line == 7 && tok.col == 8) r_inst = (uint32_t)d;
      }
      uint32_t got_a = UINT32_MAX, got_b = UINT32_MAX, got_c = UINT32_MAX, got_d = UINT32_MAX,
               got_e = UINT32_MAX, got_g = UINT32_MAX, got_h = UINT32_MAX;
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        const MsfSemaDecision *dec = &f->bound->decisions[i];
        if (dec->how != MSF_SEMA_DECIDED_ONE || dec->target_kind != MSF_SEMA_TARGET_DECL) continue;
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[dec->node].first];
        if (tok.line == 9 && tok.col == 13) got_a = dec->target;
        if (tok.line == 10 && tok.col == 11) got_b = dec->target;
        if (tok.line == 11 && tok.col == 29) got_c = dec->target;
        if (tok.line == 12 && tok.col == 22) got_d = dec->target;
        if (tok.line == 13 && tok.col == 11) got_e = dec->target;
        if (tok.line == 14 && tok.col == 13) got_g = dec->target;
        if (tok.line == 15 && tok.col == 11) got_h = dec->target;
      }
      check(s_inst != UINT32_MAX && s_stat != UINT32_MAX && r_stat != UINT32_MAX &&
                r_inst != UINT32_MAX && got_a == s_inst && got_b == s_stat && got_c == s_inst &&
                got_d == s_stat && got_e == s_stat && got_g == r_inst && got_h == r_stat,
            "S().f()/R().f() choose instance f, S.f()/R.f()/unannotated S.f choose static f, curried S.f chooses instance f");
      msf_session_free(session);

      const char *bad_src =
          "struct OnlyStatic { static func s() -> Int { 2 } }\n"
          "let bad = OnlyStatic().s()\n";
      session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "static_func_on_instance.swift", bad_src, strlen(bad_src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 1,
            "Static method called on instance reports 1 diagnostic");
      msf_session_free(session);
    }

    /* 4aa. Numbered closure parameters ($0, $1) bind to distinct implicit MsfDecl entries, each
       carrying its own solved type in decl_tys, while repeated $0 reuses the same decl. */
    {
      const char *src =
          "let s = [3, 1, 2].reduce(0) { $0 + $1 }\n"
          "let z = zip([1], [\"a\"]).map { ($0, $1) }\n"
          "let dup = [1, 2].map { $0 + $0 }\n"
          "let skip: (Int, String) -> String = { $1 }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "numbered_closure_decls.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Numbered closure parameters ($0/$1) typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      uint32_t r1_0 = UINT32_MAX, r1_1 = UINT32_MAX;
      uint32_t r2_0 = UINT32_MAX, r2_1 = UINT32_MAX;
      uint32_t r3_a = UINT32_MAX, r3_b = UINT32_MAX;
      uint32_t r4_1 = UINT32_MAX;
      for (size_t i = 0; f && i < f->bound->nrefs; i++) {
        const MsfSemaRef *ref = &f->bound->refs[i];
        if (ref->count != 1) continue;
        MsfDeclId id = msf_sema_target_decl(f->bound, f->bound->targets[ref->first]);
        if (id.where != MSF_DECL_FILE) continue;
        MsfLexerToken tok = f->lexed->toks[ref->token];
        if (tok.line == 1 && tok.col == 31) r1_0 = id.index;
        if (tok.line == 1 && tok.col == 36) r1_1 = id.index;
        if (tok.line == 2 && tok.col == 32) r2_0 = id.index;
        if (tok.line == 2 && tok.col == 36) r2_1 = id.index;
        if (tok.line == 3 && tok.col == 24) r3_a = id.index;
        if (tok.line == 3 && tok.col == 29) r3_b = id.index;
        if (tok.line == 4 && tok.col == 39) r4_1 = id.index;
      }
      bool distinct_ok = r1_0 != UINT32_MAX && r1_1 != UINT32_MAX && r1_0 != r1_1 &&
                         r2_0 != UINT32_MAX && r2_1 != UINT32_MAX && r2_0 != r2_1 &&
                         r3_a != UINT32_MAX && r3_a == r3_b && r4_1 != UINT32_MAX;
      check(distinct_ok,
            "$0 and $1 bind to distinct MsfDecl indices while repeated $0 shares one decl");
      bool types_ok = false;
      if (distinct_ok && f->bound->decl_tys) {
        char t1_0[32] = {0}, t1_1[32] = {0}, t2_0[32] = {0}, t2_1[32] = {0}, t4_1[32] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[r1_0], t1_0, sizeof t1_0);
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[r1_1], t1_1, sizeof t1_1);
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[r2_0], t2_0, sizeof t2_0);
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[r2_1], t2_1, sizeof t2_1);
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[r4_1], t4_1, sizeof t4_1);
        types_ok = strcmp(t1_0, "Int") == 0 && strcmp(t1_1, "Int") == 0 &&
                   strcmp(t2_0, "Int") == 0 && strcmp(t2_1, "String") == 0 &&
                   strcmp(t4_1, "String") == 0;
      }
      check(types_ok,
            "decl_tys records Int/Int for reduce, Int/String for zip.map, and String for { $1 }");
      msf_session_free(session);
    }

    /* 4ab. MsfSemaType.target resolves extension targets directly as MsfDeclId across files,
       nested types inside nested-only extensions, typealiases, and shadowed module qualifiers. */
    {
      const char *f1_src =
          "struct Outer {}\n"
          "struct Range {}\n";
      const char *f2_src =
          "extension Outer {\n"
          "  struct Inner {}\n"
          "}\n";
      const char *f3_src =
          "typealias AliasInner = Outer.Inner\n"
          "extension Outer.Inner { func ping() -> Int { 1 } }\n"
          "extension AliasInner {}\n"
          "extension DecodingError.Context {}\n"
          "extension Range {}\n"
          "extension Swift.Range {}\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      MsfSourceOptions src_opts = {.module = "ExtTargetMod"};
      msf_session_add_source(session, "ext_t1.swift", f1_src, strlen(f1_src), &src_opts);
      msf_session_add_source(session, "ext_t2.swift", f2_src, strlen(f2_src), &src_opts);
      msf_session_add_source(session, "ext_t3.swift", f3_src, strlen(f3_src), &src_opts);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Cross-file nested, alias, and shadowed-module extensions typecheck with 0 diagnostics");
      const MsfFile *f1 = msf_session_file(session, 0);
      const MsfFile *f2 = msf_session_file(session, 1);
      const MsfFile *f3 = msf_session_file(session, 2);
      MsfDeclId outer_id = {0}, own_range_id = {0}, inner_id = {0};
      bool non_ext_none = true;
      for (size_t t = 0; f1 && t < f1->bound->ntypes; t++) {
        const MsfSemaType *ty = &f1->bound->types[t];
        if (ty->target.where != MSF_DECL_NONE) non_ext_none = false;
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(f1->bound->names, ty->name, &len);
        if (nm && len == 5 && memcmp(nm, "Outer", 5) == 0)
          outer_id = msf_sema_file_decl(f1->bound, ty->decl);
        if (nm && len == 5 && memcmp(nm, "Range", 5) == 0)
          own_range_id = msf_sema_file_decl(f1->bound, ty->decl);
      }
      MsfDeclId ext_outer_target = {0};
      for (size_t t = 0; f2 && t < f2->bound->ntypes; t++) {
        const MsfSemaType *ty = &f2->bound->types[t];
        if (ty->extends)
          ext_outer_target = ty->target;
        else {
          if (ty->target.where != MSF_DECL_NONE) non_ext_none = false;
          inner_id = msf_sema_file_decl(f2->bound, ty->decl);
        }
      }
      MsfDeclId ext_inner_t = {0}, ext_alias_t = {0}, ext_dec_ctx_t = {0}, ext_own_range_t = {0},
                ext_swift_range_t = {0};
      int ext_seen = 0;
      for (size_t t = 0; f3 && t < f3->bound->ntypes; t++) {
        const MsfSemaType *ty = &f3->bound->types[t];
        if (!ty->extends) continue;
        if (ext_seen == 0) ext_inner_t = ty->target;
        else if (ext_seen == 1) ext_alias_t = ty->target;
        else if (ext_seen == 2) ext_dec_ctx_t = ty->target;
        else if (ext_seen == 3) ext_own_range_t = ty->target;
        else if (ext_seen == 4) ext_swift_range_t = ty->target;
        ext_seen++;
      }
      check(non_ext_none && outer_id.where == MSF_DECL_TOP && inner_id.where == MSF_DECL_MEMBER &&
                msf_decl_same(ext_outer_target, outer_id) &&
                msf_decl_same(ext_inner_t, inner_id) &&
                msf_decl_same(ext_alias_t, inner_id),
            "Cross-file extension Outer, extension Outer.Inner, and extension AliasInner carry exact target MsfDeclId");
      check(ext_dec_ctx_t.where == MSF_DECL_MEMBER && ext_dec_ctx_t.module != NULL &&
                strcmp(msf_module_name(ext_dec_ctx_t.module), "Swift") == 0 &&
                msf_decl_same(ext_own_range_t, own_range_id) &&
                ext_swift_range_t.where == MSF_DECL_TOP && ext_swift_range_t.module != NULL &&
                strcmp(msf_module_name(ext_swift_range_t.module), "Swift") == 0 &&
                !msf_decl_same(ext_swift_range_t, own_range_id),
            "Imported extension DecodingError.Context and shadowed extension Swift.Range resolve to Swift MsfDeclId");
      msf_session_free(session);
    }

    /* 4ac. A refining protocol extension default must not shadow an inherited protocol
       requirement on `any P` or `T: P` (even when the result feeds a pending outer call),
       while concrete `A()` picks `A.description` and `B()` picks `P.description`. */
    {
      const char *src =
          "protocol P: CustomStringConvertible {}\n"
          "extension P { var description: String { \"default\" } }\n"
          "struct A: P { var description: String { \"A-own\" } }\n"
          "struct B: P {}\n"
          "func use(_ x: any P) { print(x.description) }\n"
          "func gen<T: P>(_ t: T) -> String { t.description }\n"
          "let ca = A().description\n"
          "let cb = B().description\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "proto_default_vs_req.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Refining protocol extension default vs parent requirement typechecks with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool any_is_swift = false, gen_is_swift = false, a_is_own = false, b_is_default = false;
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        const MsfSemaDecision *dec = &f->bound->decisions[i];
        if (dec->how != MSF_SEMA_DECIDED_ONE || dec->chosen.where != MSF_DECL_MEMBER ||
            !dec->chosen.module)
          continue;
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[dec->node].first];
        bool is_swift = strcmp(msf_module_name(dec->chosen.module), "Swift") == 0;
        char spelled[128] = {0};
        msf_decl_spelled(&msf_sema_tables_swift, f->bound, dec->chosen, 0, spelled, sizeof spelled);
        if (tok.line == 5 && tok.col == 32 && is_swift &&
            strstr(spelled, "CustomStringConvertible.description"))
          any_is_swift = true;
        if (tok.line == 6 && tok.col == 38 && is_swift &&
            strstr(spelled, "CustomStringConvertible.description"))
          gen_is_swift = true;
        if (tok.line == 7 && tok.col == 14 && !is_swift && strstr(spelled, ".A.description"))
          a_is_own = true;
        if (tok.line == 8 && tok.col == 14 && !is_swift && strstr(spelled, ".P.description"))
          b_is_default = true;
      }
      check(any_is_swift && gen_is_swift && a_is_own && b_is_default,
            "any P and T: P choose CustomStringConvertible.description; A() chooses A.description and B() chooses P.description");
      msf_session_free(session);
    }

    /* 4ad. Nested generic type parameters with multiple `where` constraints (`where Value: P,
       Value: Q` vs `where Value: P, Value: R`) disambiguate overloads via all own conditions. */
    {
      const char *src =
          "protocol P {}\n"
          "protocol Q {}\n"
          "protocol R {}\n"
          "struct SPQ: P, Q {}\n"
          "struct SPR: P, R {}\n"
          "struct KP<A, B> {}\n"
          "class Box {\n"
          "  func pick<Value>(forKey k: KP<Box, Value>) -> Int where Value: P, Value: Q { 3 }\n"
          "  func pick<Value>(forKey k: KP<Box, Value>) -> Int where Value: P, Value: R { 4 }\n"
          "}\n"
          "let p1 = Box().pick(forKey: KP<Box, SPQ>())\n"
          "let p2 = Box().pick(forKey: KP<Box, SPR>())\n"
          "func fwd<T: P & R>(_ b: Box, _ k: KP<Box, T>) -> Int { b.pick(forKey: k) }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "nested_where_overloads.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Nested generic multiple-where overloads typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      uint32_t d_pq = UINT32_MAX, d_pr = UINT32_MAX;
      for (size_t d = 0; f && d < f->bound->ndecls; d++) {
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[f->bound->decls[d].node].first];
        if (tok.line == 8 && tok.col == 8) d_pq = (uint32_t)d;
        if (tok.line == 9 && tok.col == 8) d_pr = (uint32_t)d;
      }
      uint32_t got1 = UINT32_MAX, got2 = UINT32_MAX, got3 = UINT32_MAX;
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        const MsfSemaDecision *dec = &f->bound->decisions[i];
        if (dec->how != MSF_SEMA_DECIDED_ONE || dec->target_kind != MSF_SEMA_TARGET_DECL) continue;
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[dec->node].first];
        if (tok.line == 11 && tok.col == 16) got1 = dec->target;
        if (tok.line == 12 && tok.col == 16) got2 = dec->target;
        if (tok.line == 13 && tok.col == 58) got3 = dec->target;
      }
      check(d_pq != UINT32_MAX && d_pr != UINT32_MAX && got1 == d_pq && got2 == d_pr && got3 == d_pr,
            "KP<Box, SPQ> picks (P,Q), KP<Box, SPR> and generic <T: P & R> pick (P,R)");
      msf_session_free(session);
    }

    /* 4ae. Explicit user Equatable/Comparable operator witness (even with non-lhs/rhs parameter
       names) takes precedence over compiler synthesis, while types without one still synthesize. */
    {
      const char *src =
          "struct EqA: Equatable {\n"
          "  let v: Int\n"
          "  static func == (a: EqA, b: EqA) -> Bool { a.v == b.v }\n"
          "}\n"
          "struct AutoEq: Equatable { let v: Int }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "equatable_explicit_witness.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Explicit Equatable ==(a:b:) and synthesized AutoEq typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool eqa_found = false, auto_synth = false;
      for (size_t c = 0; f && c < f->bound->nconformances; c++) {
        const MsfSemaConformance *conf = &f->bound->conformances[c];
        uint32_t tlen = 0, plen = 0;
        const uint8_t *tn = msf_names_text(f->bound->names, f->bound->types[conf->type].name, &tlen);
        const uint8_t *pn = msf_names_text(f->bound->names, conf->protocol, &plen);
        if (!tn || !pn || plen != 9 || memcmp(pn, "Equatable", 9) != 0) continue;
        for (uint32_t w = 0; w < conf->nwitnesses; w++) {
          const MsfSemaWitness *wit = &f->bound->witnesses[conf->witnesses + w];
          if (tlen == 3 && memcmp(tn, "EqA", 3) == 0 && wit->status == MSF_SEMA_WITNESS_FOUND &&
              wit->witness.where == MSF_DECL_MEMBER && !wit->from_protocol_extension)
            eqa_found = true;
          if (tlen == 6 && memcmp(tn, "AutoEq", 6) == 0 &&
              wit->status == MSF_SEMA_WITNESS_SYNTHESIZED)
            auto_synth = true;
        }
      }
      check(eqa_found && auto_synth,
            "EqA.==(a:b:) records MSF_SEMA_WITNESS_FOUND while AutoEq keeps MSF_SEMA_WITNESS_SYNTHESIZED");
      msf_session_free(session);
    }

    /* 4af. Magic identifier literals (#file, #line, #column, #function, #fileID, #filePath)
       receive String/StaticString/Int expression types both in normal expressions and in default
       parameter values. */
    {
      const char *src =
          "func log(file: String = #file, line: Int = #line, ss: StaticString = #fileID) {}\n"
          "let f = #function\n"
          "let c = #column\n"
          "log()\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "magic_id_defaults.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Magic identifiers in default parameters and bindings typecheck with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool saw_file = false, saw_line = false, saw_ss = false, saw_fn = false, saw_col = false;
      for (size_t i = 0; f && i < f->bound->nexpr_tys; i++) {
        MsfSemaTy t = f->bound->expr_tys[i];
        if (t.kind != MSF_SEMA_TY_NOMINAL || t.nargs) continue;
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(f->bound->names, t.name, &len);
        if (!nm) continue;
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[i].first];
        if (tok.line == 1 && tok.col == 25 && len == 6 && memcmp(nm, "String", 6) == 0)
          saw_file = true;
        if (tok.line == 1 && tok.col == 44 && len == 3 && memcmp(nm, "Int", 3) == 0)
          saw_line = true;
        if (tok.line == 1 && tok.col == 70 && len == 12 && memcmp(nm, "StaticString", 12) == 0)
          saw_ss = true;
        if (tok.line == 2 && tok.col == 9 && len == 6 && memcmp(nm, "String", 6) == 0)
          saw_fn = true;
        if (tok.line == 3 && tok.col == 9 && len == 3 && memcmp(nm, "Int", 3) == 0)
          saw_col = true;
      }
      check(saw_file && saw_line && saw_ss && saw_fn && saw_col,
            "#file/#fileID/#function/#line/#column resolve to String/StaticString/Int in defaults and expressions");
      msf_session_free(session);
    }

    /* 4ag. Shared type annotation (`var x, y: Int`, `var a, b, c: Double`) propagates to
       preceding untyped, uninitialized sibling bindings while stopping at initialized ones. */
    {
      const char *src =
          "struct Point {\n"
          "  var x, y: Int\n"
          "}\n"
          "let p = Point(x: 1, y: 2)\n"
          "let px = p.x\n"
          "func mix() -> (Int, Double, Double) {\n"
          "  var a = 1, b, c: Double\n"
          "  b = 2.0; c = 3.0\n"
          "  return (a, b, c)\n"
          "}\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "shared_var_type.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Shared binding type annotation (var x, y: Int and var a = 1, b, c: Double) passes with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool x_int = false, y_int = false, a_int = false, b_dbl = false, c_dbl = false;
      for (size_t d = 0; f && f->bound->decl_tys && d < f->bound->ndecls; d++) {
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[f->bound->decls[d].node].first];
        char spelled[32] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[d], spelled, sizeof spelled);
        if (tok.line == 2 && tok.col == 7 && strcmp(spelled, "Int") == 0) x_int = true;
        if (tok.line == 2 && tok.col == 10 && strcmp(spelled, "Int") == 0) y_int = true;
        if (tok.line == 7 && tok.col == 7 && strcmp(spelled, "Int") == 0) a_int = true;
        if (tok.line == 7 && tok.col == 14 && strcmp(spelled, "Double") == 0) b_dbl = true;
        if (tok.line == 7 && tok.col == 17 && strcmp(spelled, "Double") == 0) c_dbl = true;
      }
      check(x_int && y_int && a_int && b_dbl && c_dbl,
            "var x, y: Int types x and y as Int; var a = 1, b, c: Double types a: Int, b/c: Double");
      msf_session_free(session);
    }

    /* 4ah. Metatype expressions and generic metatype parameters (`Int.self`, `T.Type`, `T.Type?`,
       `Box<Int>.self`) preserve MSF_SEMA_TY_TYPE, `parameter`, and `.Type` spelling consistently. */
    {
      const char *src =
          "func printType<T>(_ type: T.Type) { print(type) }\n"
          "let t = Int.self\n"
          "printType(Int.self)\n"
          "_ = (t == Int.self)\n"
          "struct Box<T> {}\n"
          "let b = Box<Int>.self\n"
          "func optMeta<T>(_ x: T.Type?) -> T.Type? { x }\n"
          "extension Optional { func wrappedType(_ w: Wrapped.Type) -> Wrapped.Type { w } }\n"
          "_ = (b, optMeta(Int.self))\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "metatypes.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Metatype expressions and generic metatype parameters pass with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool param_type_ok = false, decl_t_ok = false, decl_b_ok = false;
      bool opt_x_ok = false, wrapped_w_ok = false, expr_type_ok = false, expr_int_self_ok = false;
      bool fn_spelled_ok = false;
      for (size_t d = 0; f && f->bound->decl_tys && d < f->bound->ndecls; d++) {
        MsfLexerToken tok = f->lexed->toks[f->bound->decls[d].token];
        MsfSemaTy ty = f->bound->decl_tys[d];
        char spelled[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, spelled, sizeof spelled);
        if (tok.line == 1 && tok.col == 6) {
          char dsp[128] = {0};
          MsfDeclId id = {.module = f->bound->module, .index = (uint32_t)d, .where = MSF_DECL_FILE};
          msf_decl_spelled(&msf_sema_tables_swift, f->bound, id, MSF_SEMA_SPELL_TYPE, dsp, sizeof dsp);
          if (strstr(dsp, "(T.Type) -> ()")) fn_spelled_ok = true;
        }
        if (tok.line == 1 && tok.col == 21 && msf_sema_ty_is_metatype(ty) &&
            msf_sema_ty_inner(f->bound->tyargs, ty).kind == MSF_SEMA_TY_GENERIC_PARAM &&
            strcmp(spelled, "T.Type") == 0)
          param_type_ok = true;
        if (tok.line == 2 && tok.col == 5 && msf_sema_ty_is_metatype(ty) &&
            msf_sema_ty_inner(f->bound->tyargs, ty).kind == MSF_SEMA_TY_NOMINAL &&
            strcmp(spelled, "Int.Type") == 0)
          decl_t_ok = true;
        if (tok.line == 6 && tok.col == 5 && msf_sema_ty_is_metatype(ty) &&
            msf_sema_ty_inner(f->bound->tyargs, ty).kind == MSF_SEMA_TY_NOMINAL &&
            strcmp(spelled, "Box<Int>.Type") == 0)
          decl_b_ok = true;
        if (tok.line == 7 && tok.col == 19 && msf_sema_ty_is_optional(ty)) {
          MsfSemaTy mt = msf_sema_ty_inner(f->bound->tyargs, ty);
          if (msf_sema_ty_is_metatype(mt) &&
              msf_sema_ty_inner(f->bound->tyargs, mt).kind == MSF_SEMA_TY_GENERIC_PARAM &&
              strcmp(spelled, "T.Type?") == 0)
            opt_x_ok = true;
        }
        if (tok.line == 8 && tok.col == 41 && msf_sema_ty_is_metatype(ty) &&
            msf_sema_ty_inner(f->bound->tyargs, ty).kind == MSF_SEMA_TY_GENERIC_PARAM &&
            strcmp(spelled, "Wrapped.Type") == 0)
          wrapped_w_ok = true;
      }
      for (size_t id = 0; f && f->bound->expr_tys && id < f->bound->nexpr_tys; id++) {
        MsfSemaTy ty = f->bound->expr_tys[id];
        if (ty.kind == MSF_SEMA_TY_NONE) continue;
        const MsfParserNode *n = &f->parsed->nodes[id];
        uint32_t from = f->bound->expr_from && f->bound->expr_from[id] ? f->bound->expr_from[id] - 1 : n->first;
        MsfLexerToken a = f->lexed->toks[from], z = f->lexed->toks[n->end > n->first ? n->end - 1 : n->first];
        char spelled[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, spelled, sizeof spelled);
        if (a.line == 1 && a.col == 43 && z.col == 43 && msf_sema_ty_is_metatype(ty) &&
            msf_sema_ty_inner(f->bound->tyargs, ty).kind == MSF_SEMA_TY_GENERIC_PARAM &&
            strcmp(spelled, "T.Type") == 0)
          expr_type_ok = true;
        if (a.line == 2 && a.col == 9 && z.col == 13 && msf_sema_ty_is_metatype(ty) &&
            msf_sema_ty_inner(f->bound->tyargs, ty).kind == MSF_SEMA_TY_NOMINAL &&
            strcmp(spelled, "Int.Type") == 0)
          expr_int_self_ok = true;
      }
      check(fn_spelled_ok && param_type_ok && decl_t_ok && decl_b_ok && opt_x_ok && wrapped_w_ok &&
                expr_type_ok && expr_int_self_ok,
            "Metatype decls, exprs, generic T.Type/T.Type?/Wrapped.Type, and Box<Int>.Type keep MSF_SEMA_TY_TYPE & parameter");
      msf_session_free(session);
    }

    /* 4ai. Empty dictionary literal `[:]` is typed as Dictionary in binding, argument, and return places. */
    {
      const char *src =
          "let e: [Int: Bool] = [:]\n"
          "func take(_ d: [Int: Bool]) {}\n"
          "take([:])\n"
          "func make() -> [String: Int] { return [:] }\n"
          "_ = (e, make())\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "empty_dict.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Empty dictionary literal [:] in binding, argument, and return passes with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool bind_ok = false, arg_ok = false, ret_ok = false, take_one = false;
      for (size_t id = 0; f && f->bound->expr_tys && id < f->bound->nexpr_tys; id++) {
        MsfSemaTy ty = f->bound->expr_tys[id];
        if (ty.kind == MSF_SEMA_TY_NONE) continue;
        const MsfParserNode *n = &f->parsed->nodes[id];
        MsfLexerToken a = f->lexed->toks[n->first];
        char spelled[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, spelled, sizeof spelled);
        if (a.line == 1 && a.col == 22 && strcmp(spelled, "[Int : Bool]") == 0) bind_ok = true;
        if (a.line == 3 && a.col == 6 && strcmp(spelled, "[Int : Bool]") == 0) arg_ok = true;
        if (a.line == 4 && a.col == 39 && strcmp(spelled, "[String : Int]") == 0) ret_ok = true;
      }
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        const MsfSemaDecision *dec = &f->bound->decisions[i];
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[dec->node].first];
        if (tok.line == 3 && tok.col == 1 && dec->how == MSF_SEMA_DECIDED_ONE) take_one = true;
      }
      check(bind_ok && arg_ok && ret_ok && take_one,
            "Empty dictionary literal [:] gets [Int : Bool] / [String : Int] and take([:]) is DECIDED_ONE");
      msf_session_free(session);
    }

    /* 4aj. Multiline string line continuation strips trailing spaces/tabs before newline
       for plain (""" / \) and extended (#""" / \#, ##""" / \##) delimiters, including CRLF. */
    {
      const char *src =
          "let s1 = \"\"\"\n"
          "hello \\   \n"
          "world\n"
          "\"\"\"\n"
          "let s2 = #\"\"\"\n"
          "hello \\#  \n"
          "world\n"
          "\"\"\"#\n"
          "let s3 = ##\"\"\"\n"
          "  hello \\##\t \r\n"
          "  world\r\n"
          "  \"\"\"##\n"
          "let s4 = #\"\"\"\n"
          "keep \\  \n"
          "raw\n"
          "\"\"\"#\n"
          "_ = (s1, s2, s3, s4)\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "multiline_cont.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Multiline string continuations with trailing horizontal whitespace pass with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool s1_ok = false, s2_ok = false, s3_ok = false, s4_ok = false;
      for (size_t i = 0; f && i < f->bound->nliterals; i++) {
        const MsfSemaLiteralValue *lit = &f->bound->literals[i];
        if (lit->kind != MSF_SEMA_LITERAL_TEXT || !lit->known || lit->nparts != 1) continue;
        const MsfSemaStringPart *part = &f->bound->string_parts[lit->parts];
        if (part->interpolation) continue;
        const char *txt = f->bound->literal_text + part->text;
        uint32_t line = f->lexed->toks[f->parsed->nodes[lit->node].first].line;
        if (line == 1 && part->length == 11 && memcmp(txt, "hello world", 11) == 0) s1_ok = true;
        if (line == 5 && part->length == 11 && memcmp(txt, "hello world", 11) == 0) s2_ok = true;
        if (line == 9 && part->length == 11 && memcmp(txt, "hello world", 11) == 0) s3_ok = true;
        if (line == 13 && part->length == 12 && memcmp(txt, "keep \\  \nraw", 12) == 0) s4_ok = true;
      }
      check(s1_ok && s2_ok && s3_ok && s4_ok,
            "Multiline continuations (\\, \\#, \\## with spaces/tabs/CRLF) yield \"hello world\" and raw keeps unescaped \\");
      msf_session_free(session);
    }

    /* 4ak. do-catch implicit `error` (untyped `any Error` and typed `do throws(E)`) and catch
       pattern bindings (`catch E.code(let c)`, `catch let e as E`, `catch let x`, `where` guard). */
    {
      const char *src =
          "enum E: Error { case code(Int) }\n"
          "func run() throws {}\n"
          "func runTyped() throws(E) {}\n"
          "func f() {\n"
          "  do { try run() }\n"
          "  catch E.code(let c) where c > 0 { print(c) }\n"
          "  catch let e as E { print(e) }\n"
          "  catch { print(error) }\n"
          "  do throws(E) { try runTyped() }\n"
          "  catch { print(error) }\n"
          "  do { try run() }\n"
          "  catch let x { print(x) }\n"
          "}\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "do_catch.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "do-catch patterns, where guards, and implicit error pass with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool c_int = false, e_E = false, x_err = false, err_any = false, err_E = false;
      bool expr_err_any = false, expr_err_E = false;
      for (size_t d = 0; f && f->bound->decl_tys && d < f->bound->ndecls; d++) {
        MsfLexerToken tok = f->lexed->toks[f->bound->decls[d].token];
        char spelled[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[d], spelled, sizeof spelled);
        if (tok.line == 6 && tok.col == 20 && strcmp(spelled, "Int") == 0) c_int = true;
        if (tok.line == 7 && tok.col == 13 && strcmp(spelled, "E") == 0) e_E = true;
        if (tok.line == 8 && f->bound->decls[d].implicit && strcmp(spelled, "Error") == 0) err_any = true;
        if (tok.line == 10 && f->bound->decls[d].implicit && strcmp(spelled, "E") == 0) err_E = true;
        if (tok.line == 12 && tok.col == 13 && strcmp(spelled, "Error") == 0) x_err = true;
      }
      for (size_t id = 0; f && f->bound->expr_tys && id < f->bound->nexpr_tys; id++) {
        MsfSemaTy ty = f->bound->expr_tys[id];
        if (ty.kind == MSF_SEMA_TY_NONE) continue;
        const MsfParserNode *n = &f->parsed->nodes[id];
        MsfLexerToken a = f->lexed->toks[n->first];
        char spelled[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, spelled, sizeof spelled);
        if (a.line == 8 && a.col == 17 && strcmp(spelled, "Error") == 0) expr_err_any = true;
        if (a.line == 10 && a.col == 17 && strcmp(spelled, "E") == 0) expr_err_E = true;
      }
      check(c_int && e_E && x_err && err_any && err_E && expr_err_any && expr_err_E,
            "catch E.code(let c): Int, let e as E: E, let x: Error, implicit error: Error (and E for do throws(E))");
      msf_session_free(session);
    }

    /* 4al. `print(0..<10 ~= 7)` selects `Swift.RangeExpression.~=(pattern:value:)` instead of
       forcing `~=` prematurely against the `Any` top-type expectation of `print`. */
    {
      const char *src =
          "print(0..<10 ~= 7)\n"
          "print(0...10 ~= 7)\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "range_match_op.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "print(0..<10 ~= 7) and print(0...10 ~= 7) pass with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool half_open_ok = false, closed_ok = false;
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        const MsfSemaDecision *dec = &f->bound->decisions[i];
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[dec->node].first];
        char dsp[128] = {0}, tsp[128] = {0};
        msf_decl_spelled(&msf_sema_tables_swift, f->bound, dec->chosen, 0, dsp, sizeof dsp);
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, dec->type, tsp, sizeof tsp);
        if (tok.line == 1 && tok.col == 14 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strstr(dsp, "RangeExpression.~=") && strcmp(tsp, "(Range<Int>, Int) -> Bool") == 0)
          half_open_ok = true;
        if (tok.line == 2 && tok.col == 14 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strstr(dsp, "RangeExpression.~=") && strcmp(tsp, "(ClosedRange<Int>, Int) -> Bool") == 0)
          closed_ok = true;
      }
      check(half_open_ok && closed_ok,
            "0..<10 ~= 7 and 0...10 ~= 7 inside print(...) choose Swift.RangeExpression.~=(pattern:value:)");
      msf_session_free(session);
    }

    /* 4am. Direct calls to function-typed closure parameters (`$0()`, `f()`, `$0(1)`), `for-in`
       function elements, and `callAsFunction` closure parameters resolve cleanly with 0 unknowns. */
    {
      const char *src =
          "let fs: [() -> Void] = []\n"
          "fs.forEach { $0() }\n"
          "fs.forEach { f in f() }\n"
          "let gs: [(Int) -> Int] = []\n"
          "let rs = gs.map { $0(1) }\n"
          "let rs2 = gs.map { g in g(2) }\n"
          "for fn in fs { fn() }\n"
          "struct Adder { func callAsFunction(_ x: Int) -> Int { x + 1 } }\n"
          "let a1 = [Adder()].map { $0(3) }\n"
          "_ = (rs, rs2, a1)\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "call_closure_param.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Calling function-typed and callAsFunction closure parameters passes with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool d_dollar0 = false, d_f = false, d_fn = false, d_adder = false;
      bool rs_int = false, rs2_int = false, a1_int = false;
      check(f && f->bound->nunknowns == 0,
            "Calling function-typed closure parameters records 0 unknowns (no spurious callAsFunction)");
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        const MsfSemaDecision *dec = &f->bound->decisions[i];
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[dec->node].first];
        char tsp[64] = {0}, dsp[128] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, dec->type, tsp, sizeof tsp);
        msf_decl_spelled(&msf_sema_tables_swift, f->bound, dec->chosen, 0, dsp, sizeof dsp);
        if (tok.line == 2 && tok.col == 14 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strcmp(tsp, "() -> Void") == 0)
          d_dollar0 = true;
        if (tok.line == 3 && tok.col == 19 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strcmp(tsp, "() -> Void") == 0)
          d_f = true;
        if (tok.line == 7 && tok.col == 16 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strcmp(tsp, "() -> Void") == 0)
          d_fn = true;
        if (tok.line == 9 && tok.col == 26 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strstr(dsp, "Adder.callAsFunction"))
          d_adder = true;
      }
      for (size_t d = 0; f && f->bound->decl_tys && d < f->bound->ndecls; d++) {
        MsfLexerToken tok = f->lexed->toks[f->bound->decls[d].token];
        char tsp[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[d], tsp, sizeof tsp);
        if (tok.line == 5 && tok.col == 5 && strcmp(tsp, "[Int]") == 0) rs_int = true;
        if (tok.line == 6 && tok.col == 5 && strcmp(tsp, "[Int]") == 0) rs2_int = true;
        if (tok.line == 9 && tok.col == 5 && strcmp(tsp, "[Int]") == 0) a1_int = true;
      }
      check(d_dollar0 && d_f && d_fn && d_adder && rs_int && rs2_int && a1_int,
            "Closure param calls ($0(), f(), $0(1), g(2)), for-in fn(), and Adder callAsFunction resolve to exact types");
      msf_session_free(session);
    }

    /* 4an. `for _ in xs {}` visits and types its sequence expression, and `for x in xs` over
       generic `[T]` / `Range<T>` resolves `x` to type parameter `T` and member calls on `x`. */
    {
      const char *src =
          "protocol PA { func a() }\n"
          "func g<T: PA>(_ xs: [T]) {\n"
          "  for _ in xs {}\n"
          "  for x in xs { x.a() }\n"
          "}\n"
          "func h<U: Strideable>(_ r: Range<U>) where U.Stride: SignedInteger {\n"
          "  for _ in 0..<3 {}\n"
          "  for u in r { _ = u }\n"
          "}\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "for_underscore_generic.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "for _ in xs / 0..<3 and generic for x in [T] / Range<U> pass with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool seq_xs_ok = false, seq_range_ok = false, decl_x_T = false, decl_u_U = false, call_a_ok = false;
      for (size_t id = 0; f && f->bound->expr_tys && id < f->bound->nexpr_tys; id++) {
        MsfSemaTy ty = f->bound->expr_tys[id];
        if (ty.kind == MSF_SEMA_TY_NONE) continue;
        const MsfParserNode *n = &f->parsed->nodes[id];
        MsfLexerToken a = f->lexed->toks[n->first];
        char tsp[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, tsp, sizeof tsp);
        if (a.line == 3 && a.col == 12 && strcmp(tsp, "[T]") == 0) seq_xs_ok = true;
        if (a.line == 7 && a.col == 12 && strcmp(tsp, "Range<Int>") == 0) seq_range_ok = true;
      }
      for (size_t d = 0; f && f->bound->decl_tys && d < f->bound->ndecls; d++) {
        MsfLexerToken tok = f->lexed->toks[f->bound->decls[d].token];
        MsfSemaTy ty = f->bound->decl_tys[d];
        char tsp[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, tsp, sizeof tsp);
        if (tok.line == 4 && tok.col == 7 && ty.kind == MSF_SEMA_TY_GENERIC_PARAM && strcmp(tsp, "T") == 0)
          decl_x_T = true;
        if (tok.line == 8 && tok.col == 7 && ty.kind == MSF_SEMA_TY_GENERIC_PARAM && strcmp(tsp, "U") == 0)
          decl_u_U = true;
      }
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        const MsfSemaDecision *dec = &f->bound->decisions[i];
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[dec->node].first];
        char dsp[128] = {0};
        msf_decl_spelled(&msf_sema_tables_swift, f->bound, dec->chosen, 0, dsp, sizeof dsp);
        if (tok.line == 4 && tok.col == 19 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strstr(dsp, "PA.a()"))
          call_a_ok = true;
      }
      check(seq_xs_ok && seq_range_ok && decl_x_T && decl_u_U && call_a_ok,
            "for _ in xs/0..<3 types sequences, for x in [T] types x: T & resolves PA.a(), and Range<U> types u: U");
      msf_session_free(session);
    }

    /* 4ao. OptionSet array literal resolves ArrayLiteralElement via protocol-extension default
     *      (SetAlgebra.init(arrayLiteral: Self.Element...) -> OptionSet.Element = Self) for both
     *      non-generic and generic OptionSet types. */
    {
      const char *src =
          "struct MyOptions: OptionSet {\n"
          "  let rawValue: Int\n"
          "  static let opt1 = MyOptions(rawValue: 1)\n"
          "  static let opt2 = MyOptions(rawValue: 2)\n"
          "}\n"
          "let s: MyOptions = [.opt1, .opt2]\n"
          "let e: MyOptions = []\n"
          "struct GenOptions<R: FixedWidthInteger>: OptionSet {\n"
          "  let rawValue: R\n"
          "  static var a: GenOptions<R> { GenOptions(rawValue: 1) }\n"
          "}\n"
          "let g: GenOptions<UInt8> = [.a]\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "optionset_lit.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "OptionSet array literal passes with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool lit_s_ok = false, lit_e_ok = false, lit_g_ok = false;
      bool dec_opt1 = false, dec_opt2 = false, dec_a = false;
      for (size_t id = 0; f && f->bound->expr_tys && id < f->bound->nexpr_tys; id++) {
        MsfSemaTy ty = f->bound->expr_tys[id];
        if (ty.kind == MSF_SEMA_TY_NONE) continue;
        MsfLexerToken a = f->lexed->toks[f->parsed->nodes[id].first];
        char tsp[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, tsp, sizeof tsp);
        if (a.line == 6 && a.col == 20 && strcmp(tsp, "MyOptions") == 0) lit_s_ok = true;
        if (a.line == 7 && a.col == 20 && strcmp(tsp, "MyOptions") == 0) lit_e_ok = true;
        if (a.line == 12 && a.col == 28 && strcmp(tsp, "GenOptions<UInt8>") == 0) lit_g_ok = true;
      }
      for (size_t i = 0; f && i < f->bound->ndecisions; i++) {
        const MsfSemaDecision *dec = &f->bound->decisions[i];
        MsfLexerToken tok = f->lexed->toks[f->parsed->nodes[dec->node].first];
        char dsp[128] = {0};
        msf_decl_spelled(&msf_sema_tables_swift, f->bound, dec->chosen, 0, dsp, sizeof dsp);
        if (tok.line == 6 && tok.col == 22 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strstr(dsp, "MyOptions.opt1"))
          dec_opt1 = true;
        if (tok.line == 6 && tok.col == 29 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strstr(dsp, "MyOptions.opt2"))
          dec_opt2 = true;
        if (tok.line == 12 && tok.col == 30 && dec->how == MSF_SEMA_DECIDED_ONE &&
            strstr(dsp, "GenOptions.a"))
          dec_a = true;
      }
      check(lit_s_ok && lit_e_ok && lit_g_ok && dec_opt1 && dec_opt2 && dec_a,
            "OptionSet array literals resolve ArrayLiteralElement and implicit members");
      msf_session_free(session);
    }

    /* 4ap. Ternary with conflicting branch types in existential, optional-existential, superclass,
     *      and Any places resolves to the outer place type and converts each branch individually. */
    {
      const char *src =
          "protocol CB {}\n"
          "struct S: CB {}\n"
          "struct K: CB {}\n"
          "class Base {}\n"
          "class Sub1: Base {}\n"
          "class Sub2: Base {}\n"
          "func f1(_ b: Bool) -> any CB { b ? S() : K() }\n"
          "func f2(_ b: Bool) -> any CB { b ? S() : S() }\n"
          "func f3(_ b: Bool) -> (any CB)? { b ? S() : K() }\n"
          "func f4(_ b: Bool, _ n: Int, _ s: String) -> Any { b ? n : s }\n"
          "func f5(_ b: Bool) -> Base { b ? Sub1() : Sub2() }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "ternary_existential.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Ternary in existential/optional/Any/superclass contexts passes with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool f1_any = false, f2_s = false, f3_any = false, f4_any = false, f5_base = false;
      bool c_f1_s = false, c_f1_k = false, c_f3_wrap = false, c_f4_i = false, c_f4_s = false;
      bool any_failed_conv = false;
      for (size_t id = 0; f && f->bound->expr_tys && id < f->bound->nexpr_tys; id++) {
        MsfSemaTy ty = f->bound->expr_tys[id];
        if (ty.kind == MSF_SEMA_TY_NONE) continue;
        const MsfParserNode *n = &f->parsed->nodes[id];
        MsfLexerToken a = f->lexed->toks[n->first];
        MsfLexerToken z = f->lexed->toks[n->end - 1];
        char tsp[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, tsp, sizeof tsp);
        if (a.line == 7 && a.col == 32 && z.col == 44 && strcmp(tsp, "any CB") == 0) f1_any = true;
        if (a.line == 8 && a.col == 32 && z.col == 44 && strcmp(tsp, "S") == 0) f2_s = true;
        if (a.line == 9 && a.col == 35 && z.col == 47 && strcmp(tsp, "any CB") == 0) f3_any = true;
        if (a.line == 10 && a.col == 52 && z.col == 60 && strcmp(tsp, "Any") == 0) f4_any = true;
        if (a.line == 11 && a.col == 30 && z.col == 48 && strcmp(tsp, "Base") == 0) f5_base = true;
      }
      for (size_t i = 0; f && i < f->bound->nconversions; i++) {
        const MsfSemaConversion *cv = &f->bound->conversions[i];
        if (cv->converts == 0) any_failed_conv = true;
        MsfLexerToken a = f->lexed->toks[f->parsed->nodes[cv->node].first];
        char hs[64] = {0}, ws[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, cv->have, hs, sizeof hs);
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, cv->want, ws, sizeof ws);
        if (a.line == 7 && strcmp(hs, "S") == 0 && strcmp(ws, "any CB") == 0) c_f1_s = true;
        if (a.line == 7 && strcmp(hs, "K") == 0 && strcmp(ws, "any CB") == 0) c_f1_k = true;
        if (a.line == 9 && strcmp(hs, "any CB") == 0 && strcmp(ws, "(any CB)?") == 0) c_f3_wrap = true;
        if (a.line == 10 && strcmp(hs, "Int") == 0 && strcmp(ws, "Any") == 0) c_f4_i = true;
        if (a.line == 10 && strcmp(hs, "String") == 0 && strcmp(ws, "Any") == 0) c_f4_s = true;
      }
      check(f1_any && f2_s && f3_any && f4_any && f5_base &&
            c_f1_s && c_f1_k && c_f3_wrap && c_f4_i && c_f4_s && !any_failed_conv,
            "Conflicting ternary branches take outer place type with valid per-branch conversions and no failed conv");
      msf_session_free(session);
    }

    /* 4aq. Value-producing if and switch expressions (SE-0380): untyped bindings, typed places,
     *      existential branches, statement-position Void guard, and branch mismatch diagnostics. */
    {
      const char *src =
          "protocol CB {}\n"
          "struct S: CB {}\n"
          "struct K: CB {}\n"
          "@discardableResult func fi() -> Int { 1 }\n"
          "@discardableResult func fs() -> String { \"a\" }\n"
          "func stmt(_ b: Bool) -> Void { if b { fi() } else { fs() } }\n"
          "let x = 10\n"
          "let r1 = if x > 5 { 1 } else { 0 }\n"
          "let r2 = if x > 5 { \"big\" } else { \"small\" }\n"
          "let d: Double = if x > 5 { 1 } else { 2.5 }\n"
          "let sw = switch x { case 0: \"zero\"; default: \"other\" }\n"
          "func ef(_ b: Bool) -> any CB { if b { S() } else { K() } }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "if_switch_expr.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Value-producing if/switch expressions and Void statement if pass with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      bool d_r1 = false, d_r2 = false, d_sw = false;
      bool e_r1 = false, e_r2 = false, e_d1 = false, e_sw = false, e_ef = false;
      bool any_failed_conv = false;
      for (size_t d = 0; f && f->bound->decl_tys && d < f->bound->ndecls; d++) {
        MsfLexerToken tok = f->lexed->toks[f->bound->decls[d].token];
        char tsp[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, f->bound->decl_tys[d], tsp, sizeof tsp);
        if (tok.line == 8 && tok.col == 5 && strcmp(tsp, "Int") == 0) d_r1 = true;
        if (tok.line == 9 && tok.col == 5 && strcmp(tsp, "String") == 0) d_r2 = true;
        if (tok.line == 11 && tok.col == 5 && strcmp(tsp, "String") == 0) d_sw = true;
      }
      for (size_t id = 0; f && f->bound->expr_tys && id < f->bound->nexpr_tys; id++) {
        MsfSemaTy ty = f->bound->expr_tys[id];
        if (ty.kind == MSF_SEMA_TY_NONE) continue;
        const MsfParserNode *n = &f->parsed->nodes[id];
        MsfLexerToken a = f->lexed->toks[n->first];
        char tsp[64] = {0};
        msf_sema_ty_spelled(&msf_sema_tables_swift, f->bound->names, f->bound->tyargs,
                            f->bound->module, ty, tsp, sizeof tsp);
        if (a.line == 8 && a.col == 10 && strcmp(tsp, "Int") == 0) e_r1 = true;
        if (a.line == 9 && a.col == 10 && strcmp(tsp, "String") == 0) e_r2 = true;
        if (a.line == 10 && a.col == 28 && strcmp(tsp, "Double") == 0) e_d1 = true;
        if (a.line == 11 && a.col == 10 && strcmp(tsp, "String") == 0) e_sw = true;
        if (a.line == 12 && a.col == 32 && strcmp(tsp, "any CB") == 0) e_ef = true;
      }
      for (size_t i = 0; f && i < f->bound->nconversions; i++) {
        if (f->bound->conversions[i].converts == 0) any_failed_conv = true;
      }
      check(d_r1 && d_r2 && d_sw && e_r1 && e_r2 && e_d1 && e_sw && e_ef && !any_failed_conv,
            "if/switch expressions type decls, branch literals, and existential branches cleanly");
      msf_session_free(session);

      const char *bad_src =
          "let b = true\n"
          "let bad1 = if b { 1 } else { \"a\" }\n"
          "let bad2: Int = if b { 1 } else { \"a\" }\n"
          "let bad3 = switch b { case true: 1; case false: \"a\" }\n";
      MsfSession *bad_sess = msf_session_new(&sdk_keep);
      msf_session_add_source(bad_sess, "if_switch_bad.swift", bad_src, strlen(bad_src), NULL);
      check(msf_session_analyze(bad_sess) == MSF_OK && msf_session_diagnostic_count(bad_sess) == 3,
            "Mismatched if/switch expressions report exactly 3 diagnostics");
      msf_session_free(bad_sess);
    }

    /* 4ar. Heterogeneous T? ?? "nil" in Any place promotes T = Any with valid conversions, while
     *      single-scalar "A" keeps Unicode.Scalar and multi-scalar/empty strings reject Unicode.Scalar/Character. */
    {
      const char *src =
          "let b: Bool? = true\n"
          "print(b ?? \"nil\")\n"
          "let n = Int(\"42\")\n"
          "print(n ?? \"nil\")\n"
          "let sc = Unicode.Scalar(UInt16(65))\n"
          "print(sc ?? \"nil\")\n"
          "print(sc ?? \"A\")\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "nil_coalesce_any.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Heterogeneous ?? in print(...) and single-scalar sc ?? \"A\" pass with 0 diagnostics");
      const MsfFile *f = msf_session_file(session, 0);
      const struct {
        unsigned line, operator_col, literal_col, end_col;
        const char *result_type, *literal_type;
        bool widened;
      } cases[] = {
        {2, 9, 12, 16, "Any", "String", true},
        {4, 9, 12, 16, "Any", "String", true},
        {6, 10, 13, 17, "Any", "String", true},
        {7, 10, 13, 15, "Unicode.Scalar", "Unicode.Scalar", false},
      };
      for (size_t row = 0; row < sizeof cases / sizeof cases[0]; row++) {
        const MsfSemaResult *bound = f && f->bound_ok ? f->bound : NULL;
        bool expr = false, literal = false, substitution = false;
        bool left = false, right = false, failed = false;
        for (size_t id = 0; bound && id < bound->nexpr_tys; id++) {
          MsfSemaTy ty = bound->expr_tys[id];
          const MsfParserNode *node = &f->parsed->nodes[id];
          if (ty.kind == MSF_SEMA_TY_NONE || ty.calls || node->end <= node->first) continue;
          uint32_t first = bound->expr_from && bound->expr_from[id]
                               ? bound->expr_from[id] - 1 : node->first;
          MsfLexerToken start = f->lexed->toks[first];
          MsfLexerToken end = f->lexed->toks[node->end - 1];
          if (start.line != cases[row].line || end.line != cases[row].line || end.col != cases[row].end_col) continue;
          char type[64] = {0};
          msf_sema_ty_spelled(&msf_sema_tables_swift, bound->names, bound->tyargs,
                              bound->module, ty, type, sizeof type);
          if (start.col == 7 && strcmp(type, cases[row].result_type) == 0) expr = true;
          if (start.col == cases[row].literal_col && strcmp(type, cases[row].literal_type) == 0) {
            literal = true;
          }
        }
        for (size_t i = 0; bound && i < bound->ndecisions; i++) {
          const MsfSemaDecision *decision = &bound->decisions[i];
          MsfLexerToken token = f->lexed->toks[decision->token];
          if (token.line != cases[row].line || token.col != cases[row].operator_col ||
              decision->how != MSF_SEMA_DECIDED_ONE || decision->nsubs != 1) continue;
          const MsfSemaSubstitution *sub = &bound->substitutions[decision->subs];
          char type[64] = {0};
          msf_sema_ty_spelled(&msf_sema_tables_swift, bound->names, bound->tyargs,
                              bound->module, sub->type, type, sizeof type);
          substitution = sub->own && sub->known && strcmp(type, cases[row].result_type) == 0;
        }
        for (size_t i = 0; bound && i < bound->nconversions; i++) {
          const MsfSemaConversion *conversion = &bound->conversions[i];
          if (conversion->first == UINT32_MAX) continue;
          MsfLexerToken token = f->lexed->toks[conversion->first];
          if (token.line != cases[row].line) continue;
          failed |= conversion->converts == 0;
          if (conversion->converts != 1 || !conversion->known || conversion->parent) continue;
          char type[64] = {0};
          msf_sema_ty_spelled(&msf_sema_tables_swift, bound->names, bound->tyargs,
                              bound->module, conversion->want, type, sizeof type);
          if (token.col == 7 && strcmp(type, "Any?") == 0) left = true;
          if (token.col == cases[row].literal_col && strcmp(type, "Any") == 0) right = true;
        }
        check(expr && literal && substitution && !failed && (!cases[row].widened || (left && right)),
              "Nil coalescing records expression and literal types, substitution and operand conversions");
      }
      msf_session_free(session);

      const char *bad_src =
          "let sc1: Unicode.Scalar = \"nil\"\n"
          "let sc2: Unicode.Scalar = \"\"\n"
          "let ch1: Character = \"nil\"\n"
          "let ch2: Character = \"\"\n";
      MsfSession *bad_sess = msf_session_new(&sdk_keep);
      msf_session_add_source(bad_sess, "scalar_bad.swift", bad_src, strlen(bad_src), NULL);
      check(msf_session_analyze(bad_sess) == MSF_OK && msf_session_diagnostic_count(bad_sess) == 4,
            "Multi-scalar and empty strings report 4 diagnostics for Unicode.Scalar and Character");
      msf_session_free(bad_sess);
    }
    /* Tuple conversion keeps the explicit source order, also under an optional conversion. */
    {
      const char *src =
          "let source = (y: \"text\", x: 1)\n"
          "let direct: (x: Int, y: String) = source\n"
          "let wrapped: (x: Int, y: String)? = source\n"
          "let different: (a: Int, b: String) = source\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "tuple_reorder.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 3,
            "Tuple reorder warns for direct and optional conversions, rejects different labels");
      const MsfFile *file = msf_session_file(session, 0);
      const MsfSemaResult *result = file && file->bound_ok ? file->bound : NULL;
      unsigned direct = 0, wrapped = 0;
      for (size_t i = 0; result && i < result->nconversions; i++) {
        const MsfSemaConversion *conversion = &result->conversions[i];
        if (conversion->says != MSF_SEMA_SAYS_REORDER || conversion->converts != 1 ||
            !conversion->known || conversion->nsources != 2 ||
            (size_t)conversion->sources + 2 > result->nconversion_sources) continue;
        const uint32_t *sources = result->conversion_sources + conversion->sources;
        if (sources[0] == 1 && sources[1] == 0) {
          if (conversion->parent) wrapped++;
          else direct++;
        }
      }
      check(direct == 1 && wrapped == 1, "Tuple reorder records source indices [1, 0]");
      msf_session_free(session);
    }
    /* A declaration keeps a symbolic pack; each call supplies a concrete substitution. */
    {
      const char *src =
          "func count<each Item>(_ items: repeat each Item) -> Int { 0 }\n"
          "let empty = count()\n"
          "let one = count(1)\n"
          "let mixed = count(1, \"text\", true)\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "pack_signature.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "An empty, single and heterogeneous pack call typechecks");
      const MsfFile *file = msf_session_file(session, 0);
      const MsfSemaResult *result = file && file->bound_ok ? file->bound : NULL;
      bool signature = false, substitutions[3] = {false};
      for (size_t i = 0; result && i < result->ndecls; i++) {
        MsfSemaTy type = result->decl_tys[i];
        if (msf_sema_ty_is_function(type) && type.nargs == 2) {
          MsfSemaTy slot = result->tyargs[type.args];
          MsfSemaTy inner = msf_sema_ty_is_pack_expansion(slot)
                                ? msf_sema_ty_inner(result->tyargs, slot)
                                : slot;
          signature |= inner.kind == MSF_SEMA_TY_GENERIC_PARAM && inner.pack && !slot.guess;
        }
      }
      const unsigned counts[] = {0, 1, 3};
      for (size_t i = 0; result && i < result->ndecisions; i++) {
        const MsfSemaDecision *choice = &result->decisions[i];
        unsigned line = file->lexed->toks[choice->token].line;
        if (line < 2 || line > 4 || choice->how != MSF_SEMA_DECIDED_ONE || choice->nsubs != 1) continue;
        const MsfSemaSubstitution *substitution = &result->substitutions[choice->subs];
        MsfSemaTy type = substitution->type;
        substitutions[line - 2] = substitution->known && type.pack &&
                                  msf_sema_ty_is_tuple(type) &&
                                  type.nargs == counts[line - 2];
      }
      check(signature && substitutions[0] && substitutions[1] && substitutions[2],
            "Pack signature stays symbolic and substitutions retain all element types");
      msf_session_free(session);
    }
    /* Pack iteration opens its own scalar parameters, keeping their bounds. */
    {
      const char *src =
          "protocol Described { func describe() -> String }\n"
          "func inspect<each A: Described, each B>(_ left: repeat each A,\n"
          "  with right: repeat each B) -> (repeat (each A, each B)) {\n"
          "  for item in repeat each left { _ = item.describe() }\n"
          "  for item in repeat each left { _ = item.describe() }\n"
          "  for pair in repeat (each left, each right) { _ = pair.0.describe(); _ = pair.1 }\n"
          "  return (repeat (each left, each right))\n"
          "}\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "pack_iteration.swift", src, strlen(src), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "A scalar opened from a pack has the pack parameter's protocol bound");
      const MsfFile *file = msf_session_file(session, 0);
      const MsfSemaResult *result = file && file->bound_ok ? file->bound : NULL;
      MsfSemaTy items[2] = {0};
      MsfSemaTy pair = {0};
      for (size_t i = 0; result && i < result->ndecls; i++) {
        const MsfDecl *decl = &result->decls[i];
        if (decl->implicit) continue;
        unsigned line = file->lexed->toks[file->parsed->nodes[decl->node].first].line;
        if (line == 4 || line == 5) items[line - 4] = result->decl_tys[i];
        if (line == 6) pair = result->decl_tys[i];
      }
      check(items[0].kind == MSF_SEMA_TY_GENERIC_PARAM &&
                items[1].kind == MSF_SEMA_TY_GENERIC_PARAM && !items[0].pack && !items[1].pack &&
                items[0].name == items[1].name && items[0].param_scope && items[1].param_scope &&
                items[0].param_scope != items[1].param_scope,
            "Separate iterations over one pack open separate scalar parameter identities");
      bool opened_pair = false;
      if (result && msf_sema_ty_is_tuple(pair) && pair.nargs == 2) {
        MsfSemaTy left = result->tyargs[pair.args];
        MsfSemaTy right = result->tyargs[pair.args + 1];
        opened_pair = left.kind == MSF_SEMA_TY_GENERIC_PARAM &&
                      right.kind == MSF_SEMA_TY_GENERIC_PARAM && !left.pack && !right.pack &&
                      left.name == items[0].name && left.name != right.name &&
                      left.param_scope == right.param_scope &&
                      left.param_scope != items[0].param_scope &&
                      left.param_scope != items[1].param_scope;
      }
      check(opened_pair, "A tuple pattern opens one scalar type for each pack in the expansion");
      bool expansion[3] = {false};
      bool use[2] = {false};
      for (size_t i = 0; result && i < result->nexpr_tys; i++) {
        const MsfParserNode *node = &file->parsed->nodes[i];
        unsigned line = file->lexed->toks[node->first].line;
        if (line < 4 || line > 6) continue;
        MsfSemaTy type = result->expr_tys[i];
        if (node->kind == SWIFTN_PackExpansion) {
          expansion[line - 4] |= msf_sema_ty_is_pack_expansion(type);
        }
        if (line < 6 && type.kind == MSF_SEMA_TY_GENERIC_PARAM && !type.pack &&
            type.name == items[line - 4].name && type.param_scope == items[line - 4].param_scope) {
          use[line - 4] = true;
        }
      }
      check(expansion[0] && expansion[1] && expansion[2] && use[0] && use[1],
            "Expressions distinguish a pack expansion from uses of its scalar iteration binding");
      msf_session_free(session);
    }
    /* Pack expansion zipping, 1-element tuple unwrapping, spelling, and shape mismatch checks. */
    {
      const char *src_ok =
          "func pair<each T>(_ xs: repeat each T) -> (repeat each T) { (repeat each xs) }\n"
          "func pairs<each A, each B>(_ left: repeat each A, with right: repeat each B) -> (repeat (each A, each B)) {\n"
          "  (repeat (each left, each right))\n"
          "}\n"
          "let p0 = pair()\n"
          "let p1 = pair(42)\n"
          "let p3 = pair(1, \"a\", true)\n"
          "let z0 = pairs()\n"
          "let z1 = pairs(1, with: true)\n"
          "let z2 = pairs(1, \"two\", with: true, 3.0)\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "pack_zip_ok.swift", src_ok, strlen(src_ok), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "Concrete pack calls zip expansions and unwrap single-element tuples");
      const MsfFile *file = msf_session_file(session, 0);
      const MsfSemaResult *result = file && file->bound_ok ? file->bound : NULL;
      bool got_p0 = false, got_p1 = false, got_p3 = false;
      bool got_z0 = false, got_z1 = false, got_z2 = false;
      bool spelled_pack = false;
      for (size_t i = 0; result && i < result->ndecls; i++) {
        const MsfDecl *decl = &result->decls[i];
        if (decl->implicit) continue;
        uint32_t len = 0;
        const uint8_t *name = msf_names_text(result->names, decl->name, &len);
        if (!name) continue;
        char buf[128] = {0};
        size_t n = msf_sema_ty_spelled(&msf_sema_tables_swift, result->names, result->tyargs,
                                       result->module, result->decl_tys[i], buf, sizeof(buf));
        if (n >= sizeof(buf)) n = sizeof(buf) - 1;
        buf[n] = '\0';
        if (len == 4 && !memcmp(name, "pair", 4)) {
          spelled_pack = strstr(buf, "repeat each T") != NULL;
        } else if (len == 2 && !memcmp(name, "p0", 2)) {
          got_p0 = !strcmp(buf, "()");
        } else if (len == 2 && !memcmp(name, "p1", 2)) {
          got_p1 = !strcmp(buf, "Int");
        } else if (len == 2 && !memcmp(name, "p3", 2)) {
          got_p3 = !strcmp(buf, "(Int, String, Bool)");
        } else if (len == 2 && !memcmp(name, "z0", 2)) {
          got_z0 = !strcmp(buf, "()");
        } else if (len == 2 && !memcmp(name, "z1", 2)) {
          got_z1 = !strcmp(buf, "(Int, Bool)");
        } else if (len == 2 && !memcmp(name, "z2", 2)) {
          got_z2 = !strcmp(buf, "((Int, Bool), (String, Double))");
        }
      }
      check(spelled_pack && got_p0 && got_p1 && got_p3 && got_z0 && got_z1 && got_z2,
            "Pack spelling shows repeat each T and concrete calls yield exact zipped tuple types");
      msf_session_free(session);

      const char *src_bad =
          "func pairs<each A, each B>(_ left: repeat each A, with right: repeat each B) -> (repeat (each A, each B)) {\n"
          "  (repeat (each left, each right))\n"
          "}\n"
          "func badZip<each A, each B>(_ left: repeat each A, with right: repeat each B) {\n"
          "  _ = (repeat (each left, each right))\n"
          "}\n"
          "let badCall = pairs(1, \"two\", with: true)\n";
      MsfSession *bad_session = msf_session_new(&sdk_keep);
      msf_session_add_source(bad_session, "pack_zip_bad.swift", src_bad, strlen(src_bad), NULL);
      check(msf_session_analyze(bad_session) == MSF_OK &&
                msf_session_diagnostic_count(bad_session) == 2,
            "Unrelated pack expansion in body and mismatched pack call both report shape diagnostics");
      msf_session_free(bad_session);
    }
    /* Structural type system: layered Optional/Metatype/IUO/Existential/Opaque/DependentMember/
       DynamicSelf/ProtocolSelf/GenericParam depth & scope separation. */
    {
      const char *src_ok =
          "protocol P1 { associatedtype Item; func get() -> Self.Item }\n"
          "protocol P2 {}\n"
          "struct Impl: P1, P2 { typealias Item = Int; func get() -> Int { 1 } }\n"
          "let mOptMeta: Int?.Type = Optional<Int>.self\n"
          "let mMetaOpt: Int.Type? = Int.self\n"
          "let arrOfMeta: Array<Int.Type> = [Int.self]\n"
          "let metaOfArr: Array<Int>.Type = [Int].self\n"
          "let iuoOuter: Int?! = Optional<Int>.some(1)\n"
          "let iuoInner: Int!? = 1\n"
          "let exMeta: (any P1).Type = Impl.self\n"
          "let protoMeta: P1.Protocol = P1.self\n"
          "func sameComp(_ a: any P1 & P2) -> any P2 & P1 { a }\n"
          "func depChain<T: Sequence>(_ xs: T) -> T.Iterator.Element? { var it = xs.makeIterator(); return it.next() }\n"
          "protocol OuterP { associatedtype Inner: P1 }\n"
          "func depChain2<T: OuterP>(_ x: T) -> T.Inner.Item? { nil }\n"
          "class DynBase { func me() -> Self { self } }\n";
      MsfSession *session = msf_session_new(&sdk_keep);
      msf_session_add_source(session, "cd4_structural_ok.swift", src_ok, strlen(src_ok), NULL);
      check(msf_session_analyze(session) == MSF_OK && msf_session_diagnostic_count(session) == 0,
            "CD-4 structural layered types, metatypes, compositions, and dependent chains typecheck");
      const MsfFile *file = msf_session_file(session, 0);
      const MsfSemaResult *r = file && file->bound_ok ? file->bound : NULL;
      bool opt_meta_ok = false, meta_opt_ok = false, arr_meta_ok = false, meta_arr_ok = false;
      bool iuo_outer_ok = false, iuo_inner_ok = false, ex_meta_ok = false, proto_meta_ok = false;
      bool dep_chain_ok = false, dep_chain2_ok = false, proto_self_ok = false, dyn_self_ok = false;
      for (size_t d = 0; r && r->decl_tys && d < r->ndecls; d++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r->names, r->decls[d].name, &len);
        if (!nm) continue;
        MsfSemaTy ty = r->decl_tys[d];
        MsfSemaTy raw = r->decls[d].type;
        if (len == 8 && !memcmp(nm, "mOptMeta", 8)) {
          opt_meta_ok = msf_sema_ty_is_metatype(ty) &&
                        msf_sema_ty_is_optional(msf_sema_ty_inner(r->tyargs, ty));
        } else if (len == 8 && !memcmp(nm, "mMetaOpt", 8)) {
          meta_opt_ok = msf_sema_ty_is_optional(ty) &&
                        msf_sema_ty_is_metatype(msf_sema_ty_inner(r->tyargs, ty));
        } else if (len == 9 && !memcmp(nm, "arrOfMeta", 9)) {
          arr_meta_ok = ty.kind == MSF_SEMA_TY_NOMINAL && ty.nargs == 1 &&
                        msf_sema_ty_is_metatype(r->tyargs[ty.args]);
        } else if (len == 9 && !memcmp(nm, "metaOfArr", 9)) {
          meta_arr_ok = msf_sema_ty_is_metatype(ty) &&
                        msf_sema_ty_inner(r->tyargs, ty).kind == MSF_SEMA_TY_NOMINAL &&
                        msf_sema_ty_inner(r->tyargs, ty).nargs == 1;
        } else if (len == 8 && !memcmp(nm, "iuoOuter", 8)) {
          iuo_outer_ok = msf_sema_ty_is_optional(raw) && raw.iuo &&
                         msf_sema_ty_is_optional(msf_sema_ty_inner(r->tyargs, raw)) &&
                         !msf_sema_ty_inner(r->tyargs, raw).iuo;
        } else if (len == 8 && !memcmp(nm, "iuoInner", 8)) {
          iuo_inner_ok = msf_sema_ty_is_optional(raw) && !raw.iuo &&
                         msf_sema_ty_is_optional(msf_sema_ty_inner(r->tyargs, raw)) &&
                         msf_sema_ty_inner(r->tyargs, raw).iuo;
        } else if (len == 6 && !memcmp(nm, "exMeta", 6)) {
          ex_meta_ok = msf_sema_ty_is_metatype(ty) &&
                       ty.metatype_kind == MSF_SEMA_METATYPE_TYPE &&
                       msf_sema_ty_inner(r->tyargs, ty).kind == MSF_SEMA_TY_EXISTENTIAL;
        } else if (len == 9 && !memcmp(nm, "protoMeta", 9)) {
          proto_meta_ok = msf_sema_ty_is_metatype(ty) &&
                          ty.metatype_kind == MSF_SEMA_METATYPE_PROTOCOL &&
                          msf_sema_ty_inner(r->tyargs, ty).kind == MSF_SEMA_TY_EXISTENTIAL;
        } else if (len == 8 && !memcmp(nm, "depChain", 8) && msf_sema_ty_is_function(ty) && ty.nargs == 2) {
          MsfSemaTy ret = r->tyargs[ty.args + 1];
          bool raw_two = false, solved_shortened = false;
          if (msf_sema_ty_is_optional(raw)) {
            MsfSemaTy r2 = msf_sema_ty_inner(r->tyargs, raw);
            if (msf_sema_ty_is_dependent_member(r2)) {
              MsfSemaTy r1 = msf_sema_ty_inner(r->tyargs, r2);
              raw_two = msf_sema_ty_is_dependent_member(r1) &&
                        msf_sema_ty_inner(r->tyargs, r1).kind == MSF_SEMA_TY_GENERIC_PARAM;
            }
          }
          if (msf_sema_ty_is_optional(ret)) {
            MsfSemaTy s1 = msf_sema_ty_inner(r->tyargs, ret);
            solved_shortened = msf_sema_ty_is_dependent_member(s1) &&
                               msf_sema_ty_inner(r->tyargs, s1).kind == MSF_SEMA_TY_GENERIC_PARAM;
          }
          dep_chain_ok = raw_two && solved_shortened;
        } else if (len == 9 && !memcmp(nm, "depChain2", 9) && msf_sema_ty_is_function(ty) && ty.nargs == 2) {
          MsfSemaTy ret = r->tyargs[ty.args + 1];
          if (msf_sema_ty_is_optional(ret)) {
            MsfSemaTy dm2 = msf_sema_ty_inner(r->tyargs, ret);
            if (msf_sema_ty_is_dependent_member(dm2) && dm2.assoc_decl != 0) {
              MsfSemaTy dm1 = msf_sema_ty_inner(r->tyargs, dm2);
              dep_chain2_ok = msf_sema_ty_is_dependent_member(dm1) && dm1.assoc_decl != 0 &&
                              msf_sema_ty_inner(r->tyargs, dm1).kind == MSF_SEMA_TY_GENERIC_PARAM;
            }
          }
        }
        MsfLexerToken tok = file->lexed->toks[r->decls[d].token];
        if (tok.line == 1 && len == 3 && !memcmp(nm, "get", 3) && msf_sema_ty_is_function(ty) && ty.nargs == 1) {
          MsfSemaTy ret = r->tyargs[ty.args];
          if (msf_sema_ty_is_dependent_member(ret)) {
            MsfSemaTy base = msf_sema_ty_inner(r->tyargs, ret);
            proto_self_ok = base.kind == MSF_SEMA_TY_GENERIC_PARAM && base.protocol_self && ret.assoc_decl != 0;
          }
        }
        if (tok.line == 16 && len == 2 && !memcmp(nm, "me", 2) && msf_sema_ty_is_function(ty) && ty.nargs == 1) {
          dyn_self_ok = r->tyargs[ty.args].kind == MSF_SEMA_TY_DYNAMIC_SELF;
        }
      }
      check(opt_meta_ok && meta_opt_ok && arr_meta_ok && meta_arr_ok &&
                iuo_outer_ok && iuo_inner_ok && ex_meta_ok && proto_meta_ok &&
                dep_chain_ok && dep_chain2_ok && proto_self_ok && dyn_self_ok,
            "CD-4 structural AST/solver types preserve exact Optional/Metatype/IUO/Protocol/DependentMember/Self layers");
      msf_session_free(session);

      const char *src_bad =
          "protocol P {}\n"
          "struct S: P {}\n"
          "let b1: Int?.Type = Int.self\n"
          "let b2: (any P).Type = P.self\n"
          "let b3: P.Protocol = S.self\n"
          "struct Shadow<T> { func f<T>(_ x: T) -> Shadow<T> { Shadow<T>() }; func g<T>(_ x: T) -> Shadow<Int> { f(x) } }\n";
      MsfSession *bad_s = msf_session_new(&sdk_keep);
      msf_session_add_source(bad_s, "cd4_structural_bad.swift", src_bad, strlen(src_bad), NULL);
      check(msf_session_analyze(bad_s) == MSF_OK && msf_session_diagnostic_count(bad_s) >= 3,
            "CD-4 rejects Int.self -> Int?.Type, P.self -> (any P).Type, and S.self -> P.Protocol");
      msf_session_free(bad_s);

      /* explicit self_conforms, multi-extension conditional conformance, and solver-owned generic checks */
      const char *src_stage3 =
          "protocol SubErr: Error {}\n"
          "protocol BaseP {}\n"
          "struct NonHash {}\n"
          "struct SpecialTag {}\n"
          "struct MultiBox<T> {}\n"
          "extension MultiBox: BaseP where T: Comparable {}\n"
          "extension MultiBox: BaseP where T == SpecialTag {}\n"
          "func probe3(\n"
          "  _ eSend: any (Error & Sendable),\n"
          "  _ eCsc: any (Error & CustomStringConvertible),\n"
          "  _ eSub: any SubErr,\n"
          "  _ bInt: MultiBox<Int>,\n"
          "  _ bSpec: MultiBox<SpecialTag>,\n"
          "  _ bNon: MultiBox<NonHash>,\n"
          "  _ pErr: (any Error).Type,\n"
          "  _ pBase: (any BaseP).Type\n"
          ") {}\n";
      MsfSession *s3 = msf_session_new(&sdk_keep);
      msf_session_add_source(s3, "conformance_checks.swift", src_stage3, strlen(src_stage3), NULL);
      check(msf_session_analyze(s3) == MSF_OK && msf_session_diagnostic_count(s3) == 0,
            "conformance probe file typechecks");
      const MsfSemaResult *r3 = msf_session_file(s3, 0)->bound;
      MsfSemaTy tESend = {0}, tECsc = {0}, tESub = {0}, tBInt = {0}, tBSpec = {0}, tBNon = {0};
      MsfDeclId dErr3 = {0}, dBase3 = {0};
      for (size_t i = 0; i < r3->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r3->names, r3->decls[i].name, &len);
        if (!nm) continue;
        MsfSemaTy ty = r3->decls[i].type;
        if (len == 5 && !memcmp(nm, "eSend", 5)) tESend = ty;
        else if (len == 4 && !memcmp(nm, "eCsc", 4)) tECsc = ty;
        else if (len == 4 && !memcmp(nm, "eSub", 4)) tESub = ty;
        else if (len == 4 && !memcmp(nm, "bInt", 4)) tBInt = ty;
        else if (len == 5 && !memcmp(nm, "bSpec", 5)) tBSpec = ty;
        else if (len == 4 && !memcmp(nm, "bNon", 4)) tBNon = ty;
        else if (len == 4 && !memcmp(nm, "pErr", 4)) {
          dErr3 = msf_sema_ty_decl(r3, msf_sema_ty_inner(r3->tyargs, ty)).decl;
        } else if (len == 5 && !memcmp(nm, "pBase", 5)) {
          dBase3 = msf_sema_ty_decl(r3, msf_sema_ty_inner(r3->tyargs, ty)).decl;
        }
      }
      const MsfSemaTables *st3 = &msf_sema_tables_swift;
      check(msf_sema_conforms(st3, r3, tESend, dErr3) == MSF_SEMA_CONFORMS_YES &&
                msf_sema_conforms(st3, r3, tECsc, dErr3) == MSF_SEMA_CONFORMS_NO &&
                msf_sema_conforms(st3, r3, tESub, dErr3) == MSF_SEMA_CONFORMS_NO,
            "swiftc-verified existential self_conforms rule");
      check(msf_sema_conforms(st3, r3, tBInt, dBase3) == MSF_SEMA_CONFORMS_YES &&
                msf_sema_conforms(st3, r3, tBSpec, dBase3) == MSF_SEMA_CONFORMS_YES &&
                msf_sema_conforms(st3, r3, tBNon, dBase3) == MSF_SEMA_CONFORMS_NO,
            "unified conditional conformance across refined bounds and multiple extensions");
      msf_session_free(s3);

      /* declarative ranking, uninferred own params, structural param specialization, >8 requirements */
      const char *src_stage4 =
          "import Foundation\n"
          "protocol P1 {}\nprotocol P2 {}\nprotocol P3 {}\nprotocol P4 {}\nprotocol P5 {}\n"
          "protocol P6 {}\nprotocol P7 {}\nprotocol P8 {}\nprotocol P9 {}\nprotocol P10 {}\n"
          "struct ManyOK: P1, P2, P3, P4, P5, P6, P7, P8, P9, P10 {}\n"
          "struct ManyMissing10: P1, P2, P3, P4, P5, P6, P7, P8, P9 {}\n"
          "func fileSpec<T>(_ x: T) -> Int { 1 }\n"
          "func fileSpec<T: Comparable>(_ x: T) -> String { \"s\" }\n"
          "func paramSpec<T>(_ x: [T]) -> Int { 1 }\n"
          "func paramSpec(_ x: [Int]) -> String { \"s\" }\n"
          "func tenBounds<T>(_ x: T) -> String where T: P1, T: P2, T: P3, T: P4, T: P5, T: P6, T: P7, T: P8, T: P9, T: P10 { \"ten\" }\n"
          "func tenBounds<T>(_ x: T) -> Int { 0 }\n"
          "func runStage4(_ d: Data) {\n"
          "  let a = fileSpec(42)\n"
          "  let b = paramSpec([1, 2])\n"
          "  let c = d.withUnsafeBytes { ptr in ptr.count }\n"
          "  let ok10 = tenBounds(ManyOK())\n"
          "  let miss10 = tenBounds(ManyMissing10())\n"
          "  _ = (a, b, c, ok10, miss10)\n"
          "}\n";
      MsfSession *s4 = msf_session_new(&sdk_keep);
      msf_session_add_source(s4, "ranking_checks.swift", src_stage4, strlen(src_stage4), NULL);
      check(msf_session_analyze(s4) == MSF_OK && msf_session_diagnostic_count(s4) == 0,
            "ranking probe typechecks cleanly");
      const MsfSemaResult *r4 = msf_session_file(s4, 0)->bound;
      bool a_str = false, b_str = false, c_int = false, ok10_str = false, miss10_int = false;
      for (size_t i = 0; i < r4->ndecls; i++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r4->names, r4->decls[i].name, &len);
        if (!nm) continue;
        uint32_t tlen = 0;
        MsfSemaTy ty = r4->decl_tys ? r4->decl_tys[i] : r4->decls[i].type;
        const uint8_t *tnm = ty.kind == MSF_SEMA_TY_NOMINAL ? msf_names_text(r4->names, ty.name, &tlen) : NULL;
        if (!tnm) continue;
        if (len == 1 && nm[0] == 'a') a_str = (tlen == 6 && !memcmp(tnm, "String", 6));
        else if (len == 1 && nm[0] == 'b') b_str = (tlen == 6 && !memcmp(tnm, "String", 6));
        else if (len == 1 && nm[0] == 'c') c_int = (tlen == 3 && !memcmp(tnm, "Int", 3));
        else if (len == 4 && !memcmp(nm, "ok10", 4)) ok10_str = (tlen == 6 && !memcmp(tnm, "String", 6));
        else if (len == 6 && !memcmp(nm, "miss10", 6)) miss10_int = (tlen == 3 && !memcmp(tnm, "Int", 3));
      }
      check(a_str && b_str && c_int && ok10_str && miss10_int,
            "resolves file specialization, structural param subsumption, uninferred own params, and >8 conditions");
      msf_session_free(s4);

      /* directional place pairs vs interconverts, no except-borrowing, solver-recorded conversions */
      const char *src_stage5_ok =
          "import Foundation\n"
          "import CoreGraphics\n"
          "func fRaw(_ p: UnsafeRawPointer) {}\n"
          "func fPtr(_ p: UnsafePointer<Int>) {}\n"
          "func fCG(_ x: CGFloat) {}\n"
          "func okStage5(_ mp: UnsafeMutablePointer<Int>, _ cg: CGFloat, _ d: Double) {\n"
          "  fRaw(mp)\n"
          "  fPtr(mp)\n"
          "  fCG(d)\n"
          "  let x1: Double = cg\n"
          "  let x2: CGFloat = d\n"
          "  _ = [1, 2].map(\\.magnitude)\n"
          "  _ = (x1, x2)\n"
          "}\n";
      MsfSession *s5 = msf_session_new(&sdk_keep);
      msf_session_add_source(s5, "conversion_ok.swift", src_stage5_ok, strlen(src_stage5_ok), NULL);
      check(msf_session_analyze(s5) == MSF_OK && msf_session_diagnostic_count(s5) == 0,
            "valid CGFloat/Double and directional pointer conversions typecheck");
      const MsfSemaResult *r5 = msf_session_file(s5, 0)->bound;
      bool saw_keypath_conv = false, saw_pair_conv = false;
      for (size_t i = 0; i < r5->nconversions; i++) {
        if (r5->conversions[i].by == MSF_SEMA_CONVERTED_BY_KEYPATH && r5->conversions[i].converts == 1)
          saw_keypath_conv = true;
        if (r5->conversions[i].by == MSF_SEMA_CONVERTED_BY_LINE && r5->conversions[i].converts == 1)
          saw_pair_conv = true;
      }
      check(saw_keypath_conv && saw_pair_conv,
            "solver-recorded AppliedConversion materializes keypath and rule conversions");
      msf_session_free(s5);

      const char *src_stage5_bad =
          "import Foundation\n"
          "import CoreGraphics\n"
          "func fRaw(_ p: UnsafeRawPointer) {}\n"
          "func fMutRaw(_ p: UnsafeMutableRawPointer) {}\n"
          "func fPtrStr(_ p: UnsafePointer<String>) {}\n"
          "func badStage5(_ rp: UnsafeRawPointer, _ cg: CGFloat, _ mp: UnsafeMutablePointer<Int>) {\n"
          "  fMutRaw(rp)\n"
          "  fRaw(cg)\n"
          "  fPtrStr(mp)\n"
          "  let r: UnsafeRawPointer = mp\n"
          "  _ = r\n"
          "}\n";
      MsfSession *s5_bad = msf_session_new(&sdk_keep);
      msf_session_add_source(s5_bad, "conversion_bad.swift", src_stage5_bad, strlen(src_stage5_bad), NULL);
      check(msf_session_analyze(s5_bad) == MSF_OK && msf_session_diagnostic_count(s5_bad) == 4,
            "rejects CGFloat->UnsafeRawPointer, Raw->MutableRaw, mismatched pointee, and non-call pointer conversion");
      msf_session_free(s5_bad);

      /* I: target-based lowercase @myWrapper & @myGlobalActor,
         declarative >8-hop @unchecked Sendable restatement + foreign exemption, structured
         MsfSemaVersion, >64-file INDEX_VERSION=9 roundtrip, and >260 #if/#elseif branches. */
      const char *src_stage6_f1 =
          "@propertyWrapper\n"
          "public struct myWrapper {\n"
          "  public var wrappedValue: Int\n"
          "  public var projectedValue: String { \"proj\" }\n"
          "  public init(wrappedValue: Int) { self.wrappedValue = wrappedValue }\n"
          "}\n"
          "@globalActor\n"
          "public actor myGlobalActor {\n"
          "  public static let shared = myGlobalActor()\n"
          "}\n"
          "@available(macOS 14.2.1, *)\n"
          "public func modernAPI() -> Int { 7 }\n";
      const char *src_stage6_f2 =
          "public struct Holder {\n"
          "  @myWrapper public var count: Int = 5\n"
          "  @MainActor public var plainUI: Int = 1\n"
          "  public mutating func bump() { count += 1 }\n"
          "}\n"
          "public func useStage6(\n"
          "  _ fCustom: @myGlobalActor () -> Void,\n"
          "  _ fMain: @MainActor () -> Void,\n"
          "  _ fPlain: () -> Void\n"
          ") -> String {\n"
          "  var h = Holder()\n"
          "  h.bump()\n"
          "  return h.$count\n"
          "}\n";
      MsfSessionOptions s6_mod_opts = sdk_keep;
      s6_mod_opts.flags |= MSF_SESSION_MODULES;
      MsfSourceOptions s6_src_opts = {.module = "Stage6Mod"};
      MsfSession *s6 = msf_session_new(&s6_mod_opts);
      msf_session_add_source(s6, "wrapper_defs.swift", src_stage6_f1, strlen(src_stage6_f1), &s6_src_opts);
      msf_session_add_source(s6, "wrapper_use.swift", src_stage6_f2, strlen(src_stage6_f2), &s6_src_opts);
      check(msf_session_analyze(s6) == MSF_OK && msf_session_diagnostic_count(s6) == 0,
            "I lowercase @myWrapper and @myGlobalActor cross-file module typechecks cleanly");
      const MsfSemaResult *r6_2 = msf_session_file(s6, 1)->bound;
      bool custom_iso = false, main_iso = false, plain_not_iso = false;
      bool wrapper_count_only = (r6_2->nwrappers == 1);
      for (size_t d = 0; d < r6_2->ndecls; d++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(r6_2->names, r6_2->decls[d].name, &len);
        if (!nm) continue;
        MsfSemaTy ty = r6_2->decls[d].type;
        if (len == 7 && !memcmp(nm, "fCustom", 7))
          custom_iso = msf_sema_ty_is_function(ty) && ty.isolated;
        else if (len == 5 && !memcmp(nm, "fMain", 5))
          main_iso = msf_sema_ty_is_function(ty) && ty.isolated;
        else if (len == 6 && !memcmp(nm, "fPlain", 6))
          plain_not_iso = msf_sema_ty_is_function(ty) && !ty.isolated;
      }
      if (wrapper_count_only) {
        uint32_t wlen = 0;
        const uint8_t *wnm = msf_names_text(r6_2->names, r6_2->decls[r6_2->wrappers[0].decl].name, &wlen);
        wrapper_count_only = wnm && wlen == 5 && !memcmp(wnm, "count", 5) &&
                             r6_2->wrappers[0].storage != UINT32_MAX &&
                             r6_2->wrappers[0].projection != UINT32_MAX;
      }
      check(wrapper_count_only && custom_iso && main_iso && plain_not_iso,
            "I target-based classification synthesizes @myWrapper twins, ignores @MainActor var, and isolates @myGlobalActor/@MainActor fn types");

      /* Structured MsfSemaVersion via msf_decl_info on module top-level modernAPI */
      bool avail_ok = false;
      if (r6_2->module) {
        MsfDeclId top_id = {0};
        if (msf_module_tops_named(r6_2->module, "modernAPI", 9, &top_id, 1) == 1) {
          MsfDeclInfo info = {0};
          if (msf_decl_info(top_id, &info) && info.avail_version.nparts == 3 &&
              info.avail_version.parts[0] == 14 && info.avail_version.parts[1] == 2 &&
              info.avail_version.parts[2] == 1) {
            uint32_t plen = 0;
            const uint8_t *ptxt =
                msf_names_text(msf_module_names(r6_2->module), info.avail_version.platform, &plen);
            avail_ok = ptxt && plen == 5 && !memcmp(ptxt, "macOS", 5);
          }
        }
      }
      check(avail_ok,
            "I msf_decl_info exposes structured MsfSemaVersion {macOS, 14.2.1}");
      msf_session_free(s6);

      /* Standalone (no SDK) lowercase @myGlobalActor + @MainActor function isolation */
      const char *src_standalone_iso =
          "@globalActor actor myLocalActor { static let shared = myLocalActor() }\n"
          "func standaloneIso(_ a: @myLocalActor () -> Void, _ b: @MainActor () -> Void) {}\n";
      MsfSession *s6_bare = one(src_standalone_iso, MSF_SESSION_KEEP);
      check(msf_session_analyze(s6_bare) == MSF_OK, "I standalone isolation file analyzes");
      const MsfSemaResult *rbare = msf_session_file(s6_bare, 0)->bound;
      bool bare_a_iso = false, bare_b_iso = false;
      for (size_t d = 0; rbare && d < rbare->ndecls; d++) {
        uint32_t len = 0;
        const uint8_t *nm = msf_names_text(rbare->names, rbare->decls[d].name, &len);
        if (!nm || len != 1) continue;
        if (nm[0] == 'a') bare_a_iso = msf_sema_ty_is_function(rbare->decls[d].type) && rbare->decls[d].type.isolated;
        if (nm[0] == 'b') bare_b_iso = msf_sema_ty_is_function(rbare->decls[d].type) && rbare->decls[d].type.isolated;
      }
      check(bare_a_iso && bare_b_iso,
            "I standalone mode marks both @myLocalActor and @MainActor function types isolated");
      msf_session_free(s6_bare);

      /* Declarative @unchecked Sendable restatement across 12-hop inheritance + foreign module exemption */
      const char *src_12hop =
          "class C0: @unchecked Sendable {}\n"
          "class C1: C0 {}\nclass C2: C1 {}\nclass C3: C2 {}\nclass C4: C3 {}\n"
          "class C5: C4 {}\nclass C6: C5 {}\nclass C7: C6 {}\nclass C8: C7 {}\n"
          "class C9: C8 {}\nclass C10: C9 {}\nclass C11: C10 {}\n"
          "class C12: C11, @unchecked Sendable {}\n";
      MsfSession *s6_restate = msf_session_new(&sdk_keep);
      msf_session_add_source(s6_restate, "restate_12hop.swift", src_12hop, strlen(src_12hop), NULL);
      check(msf_session_analyze(s6_restate) == MSF_OK &&
                msf_session_diagnostic_count(s6_restate) == 1 &&
                msf_session_diagnostic(s6_restate, 0)->severity == MSF_WARNING,
            "I declarative @unchecked Sendable restatement warns across 12-hop inheritance");
      msf_session_free(s6_restate);

      /* Foreign module exemption (`msf_module_foreign`) + 70-file INDEX_VERSION=9 roundtrip */
      {
        MsfModule *fmod = msf_module_new();
        msf_module_named(fmod, "ForeignC", 0);
        msf_module_foreign(fmod);
        const char *fsrc = "open class ForeignBase: @unchecked Sendable { public init() {} }\n";
        MsfLexerResult flex = {0};
        MsfParserResult ftree = {0};
        MsfNames fnames;
        MsfSemaResult fdecl = {0};
        msf_names_init(&fnames);
        msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)fsrc, (uint32_t)strlen(fsrc), &flex);
        msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)fsrc, &flex);
        msf_parser_parse(&msf_parser_tables_swift, &msf_lexer_tables_swift, (const uint8_t *)fsrc, flex.toks, flex.ntoks, NULL, &ftree);
        msf_sema_declare(&msf_sema_tables_swift, &msf_parser_tables_swift, (const uint8_t *)fsrc,
                         flex.toks, &ftree, &fnames, NULL, NULL, 0, &fdecl);
        msf_module_add(fmod, 0, &fdecl, &fnames, flex.toks);
        msf_module_seal(fmod);
        msf_sema_free(&fdecl);
        msf_names_free(&fnames);
        msf_parser_free(&ftree);
        msf_lexer_free(&flex);

        const char *sub_foreign = "class SubForeign: ForeignBase, @unchecked Sendable {}\n";
        MsfLexerResult slex = {0};
        MsfParserResult stree = {0};
        MsfNames snames;
        MsfSemaResult sbound = {0};
        msf_names_init(&snames);
        msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)sub_foreign,
                      (uint32_t)strlen(sub_foreign), &slex);
        msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)sub_foreign, &slex);
        msf_parser_parse(&msf_parser_tables_swift, &msf_lexer_tables_swift, (const uint8_t *)sub_foreign, slex.toks,
                         slex.ntoks, NULL, &stree);
        const MsfModule *outs[1] = {fmod};
        bool sub_ok = msf_sema_bind(&msf_sema_tables_swift, &msf_parser_tables_swift,
                                    (const uint8_t *)sub_foreign, slex.toks, &stree, &snames, NULL,
                                    1, outs, NULL, 1, 0, NULL, &sbound);
        check(sub_ok && sbound.ndiags == 0,
              "I foreign module @unchecked Sendable base class is exempted by native fact");
        msf_sema_free(&sbound);
        msf_names_free(&snames);
        msf_parser_free(&stree);
        msf_lexer_free(&slex);
        msf_module_free(fmod);

        /* 70-file module save/load roundtrip preserving attrs & avail_version */
        MsfModule *m70 = msf_module_new();
        msf_module_named(m70, "Wide70Mod", 0);
        for (uint32_t fi = 0; fi < 70; fi++) {
          char fbuf[256];
          int flen = fi == 0
                         ? snprintf(fbuf, sizeof fbuf,
                                    "@globalActor public actor ga0 { public static let shared = ga0() }\n")
                         : snprintf(fbuf, sizeof fbuf,
                                    "@available(macOS 15.%u, *) @ga0 public func fn%u() -> Int { %u }\n",
                                    fi, fi, fi);
          MsfLexerResult lx = {0};
          MsfParserResult pr = {0};
          MsfNames nm;
          MsfSemaResult sr = {0};
          msf_names_init(&nm);
          msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)fbuf, (uint32_t)flen, &lx);
          msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)fbuf, &lx);
          msf_parser_parse(&msf_parser_tables_swift, &msf_lexer_tables_swift, (const uint8_t *)fbuf, lx.toks, lx.ntoks, NULL, &pr);
          msf_sema_declare(&msf_sema_tables_swift, &msf_parser_tables_swift, (const uint8_t *)fbuf,
                           lx.toks, &pr, &nm, NULL, NULL, 0, &sr);
          msf_module_add(m70, fi, &sr, &nm, lx.toks);
          msf_sema_free(&sr);
          msf_names_free(&nm);
          msf_parser_free(&pr);
          msf_lexer_free(&lx);
        }
        msf_module_seal(m70);
        uint8_t *saved_bytes = NULL;
        size_t saved_len = msf_module_save(m70, &msf_sema_tables_swift, 12345, &saved_bytes);
        MsfModule *loaded70 = saved_len
                                  ? msf_module_load(&msf_sema_tables_swift, 12345, 0, saved_bytes,
                                                    saved_len)
                                  : NULL;
        bool roundtrip_ok = loaded70 != NULL &&
                            msf_module_fingerprint(loaded70) == msf_module_fingerprint(m70);
        if (roundtrip_ok) {
          MsfDeclId fn69 = {0};
          MsfDeclInfo info69 = {0};
          roundtrip_ok = msf_module_tops_named(loaded70, "fn69", 4, &fn69, 1) == 1 &&
                         msf_decl_info(fn69, &info69) && info69.place.file == 69 &&
                         info69.avail_version.nparts == 2 &&
                         info69.avail_version.parts[0] == 15 &&
                         info69.avail_version.parts[1] == 69;
        }
        check(roundtrip_ok,
              "I INDEX_VERSION=9 roundtrips 70-file module with file=69 and avail_version");
        /* A valid .lxmodule header with a truncated payload must be rejected. */
        MsfModule *truncated = saved_len
                                   ? msf_module_load(&msf_sema_tables_swift, 12345, 0,
                                                     saved_bytes, saved_len - 1)
                                   : NULL;
        check(loaded70 != NULL && truncated == NULL, "truncated .lxmodule payload is rejected");
        msf_module_free(truncated);
        free(saved_bytes);
        msf_module_free(loaded70);
        msf_module_free(m70);

        /* msf_module_save/load relocates ModuleType.file, preserves UINT32_MAX name_file,
           and rejects corrupted payload bytes cleanly. */
        {
          const char *src_b3 = "public struct Box { public var v: Int = 0 }\n";
          MsfLexerResult lx = {0};
          MsfParserResult pr = {0};
          MsfNames nm;
          MsfSemaResult sr = {0};
          msf_names_init(&nm);
          msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)src_b3, (uint32_t)strlen(src_b3), &lx);
          msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)src_b3, &lx);
          msf_parser_parse(&msf_parser_tables_swift, &msf_lexer_tables_swift, (const uint8_t *)src_b3,
                           lx.toks, lx.ntoks, NULL, &pr);
          msf_sema_declare(&msf_sema_tables_swift, &msf_parser_tables_swift, (const uint8_t *)src_b3,
                           lx.toks, &pr, &nm, NULL, NULL, 0, &sr);

          MsfModule *m_b3 = msf_module_new();
          msf_module_named(m_b3, "SynthMod", UINT32_MAX);
          msf_module_add(m_b3, 7, &sr, &nm, lx.toks);
          msf_module_seal(m_b3);

          uint8_t *blob = NULL;
          size_t blob_len = msf_module_save(m_b3, &msf_sema_tables_swift, 777, &blob);
          MsfModule *loaded_b3 = blob_len
                                     ? msf_module_load(&msf_sema_tables_swift, 777, 100, blob, blob_len)
                                     : NULL;
          bool reloc_ok = loaded_b3 != NULL && msf_module_ntypes(loaded_b3) == 1;
          if (reloc_ok) {
            MsfSemaTypeInfo ti = {0};
            MsfDeclId box_decl = {0};
            MsfDeclInfo di = {0};
            reloc_ok = msf_module_type(loaded_b3, 0, &ti) && ti.file == 100 &&
                       msf_module_tops_named(loaded_b3, "Box", 3, &box_decl, 1) == 1 &&
                       msf_decl_info(box_decl, &di) && di.place.file == 100;
          }
          /* Re-saving the loaded module must keep name_file == UINT32_MAX (not turn it into 100). */
          uint8_t *blob2 = NULL;
          size_t blob2_len = loaded_b3 ? msf_module_save(loaded_b3, &msf_sema_tables_swift, 777, &blob2) : 0;
          bool sentinel_ok = blob2_len == blob_len && blob2 != NULL && memcmp(blob, blob2, blob_len) == 0;
          /* Flipping a payload byte invalidates hash / bounds and must be rejected. */
          bool corrupt_rejected = false;
          if (blob_len > 64) {
            uint8_t *corrupt = malloc(blob_len);
            if (corrupt) {
              memcpy(corrupt, blob, blob_len);
              corrupt[blob_len - 8] ^= 0xffu;
              MsfModule *bad = msf_module_load(&msf_sema_tables_swift, 777, 100, corrupt, blob_len);
              corrupt_rejected = bad == NULL;
              msf_module_free(bad);
              free(corrupt);
            }
          }
          check(reloc_ok && sentinel_ok && corrupt_rejected,
                "module save/load relocates ModuleType.file, preserves UINT32_MAX name_file, rejects corruption");

          free(blob2);
          free(blob);
          msf_module_free(loaded_b3);
          msf_module_free(m_b3);
          msf_sema_free(&sr);
          msf_names_free(&nm);
          msf_parser_free(&pr);
          msf_lexer_free(&lx);
        }

        /* deeply nested `#if` condition does not stack-overflow msf_sema_conditions. */
        {
          size_t depth = 600;
          size_t cap = depth * 2 + 64;
          char *deep_if = malloc(cap);
          if (deep_if) {
            size_t pos = (size_t)snprintf(deep_if, cap, "#if ");
            for (size_t i = 0; i < depth; i++) deep_if[pos++] = '!';
            pos += (size_t)snprintf(deep_if + pos, cap - pos, "DEBUG\nlet x = 1\n#endif\n");
            MsfLexerResult lx = {0};
            MsfParserResult pr = {0};
            MsfSemaCompiled comp = {0};
            MsfSemaConditions given = {0};
            msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)deep_if, (uint32_t)pos, &lx);
            msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)deep_if, &lx);
            msf_parser_parse(&msf_parser_tables_swift, &msf_lexer_tables_swift, (const uint8_t *)deep_if,
                             lx.toks, lx.ntoks, NULL, &pr);
            bool ok_cond = msf_sema_conditions(&msf_sema_tables_swift, (const uint8_t *)deep_if,
                                               lx.toks, &pr, &given, &comp) &&
                           !comp.out_of_memory && comp.nbranches == 1 &&
                           comp.branches[0].taken == MSF_SEMA_BRANCH_UNKNOWN;
            check(ok_cond, "deeply nested #if condition returns UNKNOWN without stack overflow");
            msf_sema_compiled_free(&comp);
            msf_parser_free(&pr);
            msf_lexer_free(&lx);
            free(deep_if);
          }
        }
      }

      /* >260 #if/#elseif branches */
      {
        size_t cap = 16384, pos = 0;
        char *if_src = malloc(cap);
        for (int i = 0; i < 265; i++) {
          pos += (size_t)snprintf(if_src + pos, cap - pos, "%s FLAG_%d\nlet picked = %d\n",
                                  i == 0 ? "#if" : "#elseif", i, i);
        }
        pos += (size_t)snprintf(if_src + pos, cap - pos, "#endif\n");
        const char *active_flags[] = {"FLAG_263"};
        MsfSessionOptions cond_opts = {.flags = MSF_SESSION_KEEP,
                                       .config_flags = active_flags,
                                       .nconfig_flags = 1};
        MsfSession *s_cond = msf_session_new(&cond_opts);
        msf_session_add_source(s_cond, "many_branches.swift", if_src, pos, NULL);
        const MsfFile *cf = msf_session_analyze(s_cond) == MSF_OK ? msf_session_file(s_cond, 0) : NULL;
        check(cf && cf->nbranches == 1 && cf->branches[0].taken == 263,
              "I dynamic #if/#elseif evaluates branch 263");
        msf_session_free(s_cond);
        free(if_src);
      }

      /* Targeted semantic regression tests */
      {
        /* Direct msf_sema_bind excludes `#if false` dead branches (no exhaustive error) */
        const char *if_false_src =
            "enum E { case a, b }\n"
            "func f(_ e: E) {\n"
            "  #if false\n"
            "  switch e {\n"
            "  case .a: break\n"
            "  }\n"
            "  #endif\n"
            "}\n";
        MsfLexerResult lex_b3 = {0};
        MsfParserResult parse_b3 = {0};
        MsfSemaResult sema_b3 = {0};
        MsfNames names_b3 = {0};
        msf_lexer_run(&msf_lexer_tables_swift, (const uint8_t *)if_false_src,
                      (uint32_t)strlen(if_false_src), &lex_b3);
        msf_lexer_significant(&msf_lexer_tables_swift, (const uint8_t *)if_false_src, &lex_b3);
        msf_parser_parse(&msf_parser_tables_swift, &msf_lexer_tables_swift,
                         (const uint8_t *)if_false_src, lex_b3.toks, lex_b3.ntoks, NULL, &parse_b3);
        msf_names_init(&names_b3);
        bool ok_b3 = msf_sema_bind(&msf_sema_tables_swift, &msf_parser_tables_swift,
                                   (const uint8_t *)if_false_src, lex_b3.toks, &parse_b3,
                                   &names_b3, NULL, 0, NULL, NULL, 0, 0, NULL, &sema_b3);
        check(ok_b3 && sema_b3.ndiags == 0,
              "direct msf_sema_bind drops `#if false` dead branch without diagnostics");
        msf_sema_free(&sema_b3);
        msf_names_free(&names_b3);
        msf_parser_free(&parse_b3);
        msf_lexer_free(&lex_b3);

        /* Unknown `#if targetEnvironment(simulator) ... #else ...` produces no ambiguous_use */
        const char *unk_if_src =
            "#if targetEnvironment(simulator)\n"
            "func platformVal() -> Int { 1 }\n"
            "#else\n"
            "func platformVal() -> Int { 2 }\n"
            "#endif\n"
            "let v = platformVal()\n";
        MsfSession *s_b3 = msf_session_new(&sdk_keep);
        msf_session_add_source(s_b3, "unk_if.swift", unk_if_src, strlen(unk_if_src), NULL);
        check(msf_session_analyze(s_b3) == MSF_OK && msf_session_diagnostic_count(s_b3) == 0,
              "unknown `#if/#else` competing decls do not emit spurious ambiguous_use");
        msf_session_free(s_b3);

        /* >255 enum cases still diagnoses illegal raw-value payload on case 0 */
        size_t cap_e = 16384, pos_e = 0;
        char *enum_src = malloc(cap_e);
        pos_e += (size_t)snprintf(enum_src + pos_e, cap_e - pos_e,
                                  "enum BigRaw: Int {\n  case c0(Int)\n");
        for (int i = 1; i <= 260; i++) {
          pos_e += (size_t)snprintf(enum_src + pos_e, cap_e - pos_e, "  case c%d\n", i);
        }
        pos_e += (size_t)snprintf(enum_src + pos_e, cap_e - pos_e, "}\n");
        MsfSession *s_b4a = msf_session_new(&sdk_keep);
        msf_session_add_source(s_b4a, "big_raw.swift", enum_src, pos_e, NULL);
        check(msf_session_analyze(s_b4a) == MSF_OK && msf_session_diagnostic_count(s_b4a) > 0,
              ">255 enum cases still catches raw-value associated payload on case 0");
        msf_session_free(s_b4a);
        free(enum_src);

        /* >512 statements in non-throwing closure still catches trailing `try` */
        size_t cap_c = 32768, pos_c = 0;
        char *clos_src = malloc(cap_c);
        pos_c += (size_t)snprintf(clos_src + pos_c, cap_c - pos_c,
                                  "func boom() throws -> Int { 1 }\n"
                                  "let cl: () -> Void = {\n");
        for (int i = 0; i < 520; i++) {
          pos_c += (size_t)snprintf(clos_src + pos_c, cap_c - pos_c, "  _ = %d\n", i);
        }
        pos_c += (size_t)snprintf(clos_src + pos_c, cap_c - pos_c, "  _ = try boom()\n}\n");
        MsfSession *s_b4b = msf_session_new(&sdk_keep);
        msf_session_add_source(s_b4b, "big_closure.swift", clos_src, pos_c, NULL);
        check(msf_session_analyze(s_b4b) == MSF_OK && msf_session_diagnostic_count(s_b4b) > 0,
              ">512 statement closure still diagnoses throwing call at end");
        msf_session_free(s_b4b);
        free(clos_src);

        /* Generic parameter `T` in unconstrained function does not inherit `T: MyP` from sibling */
        const char *b5_src =
            "protocol MyP {}\n"
            "func constrained<T: MyP>(_ a: T) {}\n"
            "func unconstrained<T>(_ b: T, _ p: (any MyP).Type) {}\n";
        MsfSession *s_b5 = msf_session_new(&sdk_keep);
        msf_session_add_source(s_b5, "gen_scope.swift", b5_src, strlen(b5_src), NULL);
        check(msf_session_analyze(s_b5) == MSF_OK && msf_session_diagnostic_count(s_b5) == 0,
              "generic scope probe compiles");
        const MsfSemaResult *r_b5 = msf_session_file(s_b5, 0)->bound;
        MsfSemaTy b_ty = {0};
        MsfDeclId p_id = {0};
        for (size_t i = 0; i < r_b5->ndecls; i++) {
          uint32_t len = 0;
          const uint8_t *nm = msf_names_text(r_b5->names, r_b5->decls[i].name, &len);
          if (nm && len == 1 && nm[0] == 'b') b_ty = r_b5->decls[i].type;
          if (nm && len == 3 && memcmp(nm, "MyP", 3) == 0)
            p_id = (MsfDeclId){.where = MSF_DECL_FILE, .index = (uint32_t)i};
        }
        check(b_ty.kind == MSF_SEMA_TY_GENERIC_PARAM && p_id.where == MSF_DECL_FILE &&
                  msf_sema_conforms(&msf_sema_tables_swift, r_b5, b_ty, p_id) != MSF_SEMA_CONFORMS_YES,
              "unconstrained <T> does not cross-contaminate from sibling <T: MyP>");
        msf_session_free(s_b5);

        /* @resultBuilder works on free func, nominal initializer (VStack), and member call (.sheet) */
        const char *b8_src =
            "struct Out {}\n"
            "@resultBuilder struct B {\n"
            "  static func buildBlock(_ x: Out) -> Out { x }\n"
            "  static func buildExpression(_ x: Int) -> Out { Out() }\n"
            "}\n"
            "func freeB(@B _ content: () -> Out) {}\n"
            "struct VStack { init(@B _ content: () -> Out) {} }\n"
            "struct View { func sheet(@B _ content: () -> Out) -> View { self } }\n"
            "func testBuilders() {\n"
            "  freeB { 42 }\n"
            "  _ = VStack { 42 }\n"
            "  _ = View().sheet { 42 }\n"
            "}\n";
        MsfSession *s_b8 = msf_session_new(&sdk_keep);
        msf_session_add_source(s_b8, "builders_b8.swift", b8_src, strlen(b8_src), NULL);
        check(msf_session_analyze(s_b8) == MSF_OK && msf_session_diagnostic_count(s_b8) == 0,
              "@resultBuilder resolves on free func, nominal init, and chained member call");
        msf_session_free(s_b8);

        /* Canonical redeclaration catches `Int` vs `typealias MyInt = Int` */
        const char *d3_src =
            "typealias MyInt = Int\n"
            "func dup(_ x: Int) {}\n"
            "func dup(_ x: MyInt) {}\n";
        MsfSession *s_d3 = msf_session_new(&sdk_keep);
        msf_session_add_source(s_d3, "redecl_alias.swift", d3_src, strlen(d3_src), NULL);
        check(msf_session_analyze(s_d3) == MSF_OK && msf_session_diagnostic_count(s_d3) == 1,
              "canonical redeclare diagnoses duplicate signature through typealias");
        msf_session_free(s_d3);

        /* Cross-module ambiguity: equally specific functions from two imported modules */
        {
          const char *mod_a = "public func crossAmb(_ x: Int) -> Int { x }\n";
          const char *mod_b = "public func crossAmb(_ x: Int) -> Int { x }\n";
          const char *use_amb =
              "import ModA\n"
              "import ModB\n"
              "let _ = crossAmb(42)\n";
          const char *use_qual =
              "import ModA\n"
              "import ModB\n"
              "let _ = ModA.crossAmb(42)\n";
          MsfSessionOptions cm_opts = sdk_keep;
          cm_opts.flags |= MSF_SESSION_MODULES;
          MsfSourceOptions opt_a = {.module = "ModA", .library = true};
          MsfSourceOptions opt_b = {.module = "ModB", .library = true};
          MsfSourceOptions opt_u = {.module = "App"};
          MsfSession *s_cm = msf_session_new(&cm_opts);
          msf_session_add_source(s_cm, "mod_a.swift", mod_a, strlen(mod_a), &opt_a);
          msf_session_add_source(s_cm, "mod_b.swift", mod_b, strlen(mod_b), &opt_b);
          msf_session_add_source(s_cm, "use_amb.swift", use_amb, strlen(use_amb), &opt_u);
          check(msf_session_analyze(s_cm) == MSF_OK && msf_session_diagnostic_count(s_cm) == 1 &&
                    msf_session_diagnostic(s_cm, 0)->severity == MSF_ERROR &&
                    strstr(msf_session_diagnostic(s_cm, 0)->message, "ambiguous use of 'crossAmb'"),
                "cross-module ambiguity emits error on unqualified tie between ModA and ModB");
          msf_session_free(s_cm);

          MsfSession *s_cmq = msf_session_new(&cm_opts);
          msf_session_add_source(s_cmq, "mod_a.swift", mod_a, strlen(mod_a), &opt_a);
          msf_session_add_source(s_cmq, "mod_b.swift", mod_b, strlen(mod_b), &opt_b);
          msf_session_add_source(s_cmq, "use_qual.swift", use_qual, strlen(use_qual), &opt_u);
          check(msf_session_analyze(s_cmq) == MSF_OK && msf_session_diagnostic_count(s_cmq) == 0,
                "qualified ModA.crossAmb resolves cleanly without ambiguity");
          msf_session_free(s_cmq);
        }

        /* Overload disambiguation by single- and multi-statement closure return types */
        {
          const char *clo_src =
              "func cloA(_ f: (Int) -> Int) -> Int { f(1) }\n"
              "func cloA(_ f: (Int) -> String) -> String { f(1) }\n"
              "func cloOpt(_ f: (Int) -> Int) -> Int { f(1) }\n"
              "func cloOpt(_ f: (Int) -> String?) -> String? { f(1) }\n"
              "func runClo() {\n"
              "  let a = cloA { $0 + 1 }\n"
              "  let b = cloA { x in x + 1 }\n"
              "  let c = cloA { _ in \"hi\" }\n"
              "  let d = cloA { x in let y = x + 1; return y }\n"
              "  let e = cloA { x in let s = \"\\(x)\"; return s }\n"
              "  let f = cloOpt { _ in \"hi\" }\n"
              "  let g = cloA { x in x.description }\n"
              "  let _: (Int, Int, String, Int, String, String?, String) = (a, b, c, d, e, f, g)\n"
              "}\n";
          MsfSessionOptions clo_opts = sdk_keep;
          clo_opts.sema_flags |= MSF_SEMA_DECISIONS | MSF_SEMA_EXPR_TYPES;
          MsfSession *s_clo = msf_session_new(&clo_opts);
          msf_session_add_source(s_clo, "clo_overload.swift", clo_src, strlen(clo_src), NULL);
          check(msf_session_analyze(s_clo) == MSF_OK && msf_session_diagnostic_count(s_clo) == 0,
                "closure body return types disambiguate overloaded calls cleanly");
          const MsfSemaResult *r_clo = msf_session_file(s_clo, 0)->bound;
          int clo_ones = 0, clo_ties = 0;
          for (size_t i = 0; i < r_clo->ndecisions; i++) {
            const MsfSemaDecision *dec = &r_clo->decisions[i];
            if (!dec->call) continue;
            uint32_t ref_name = MSF_SEMA_NO_NAME;
            for (size_t j = 0; j < r_clo->nrefs; j++) {
              if (r_clo->refs[j].token == dec->token) {
                ref_name = r_clo->refs[j].name;
                break;
              }
            }
            if (ref_name == MSF_SEMA_NO_NAME) continue;
            uint32_t len = 0;
            const uint8_t *nm = msf_names_text(r_clo->names, ref_name, &len);
            if (nm && ((len == 4 && memcmp(nm, "cloA", 4) == 0) ||
                       (len == 6 && memcmp(nm, "cloOpt", 6) == 0))) {
              if (dec->how == MSF_SEMA_DECIDED_ONE) clo_ones++;
              else if (dec->how == MSF_SEMA_DECIDED_TIE) clo_ties++;
            }
          }
          check(clo_ones == 7 && clo_ties == 0,
                "all 7 closure-overloaded calls resolve to MSF_SEMA_DECIDED_ONE with 0 ties");
          msf_session_free(s_clo);
        }
      }
    }
  } else {
    printf("skip the SDK's interfaces (no SDK given)\n");
  }
  return failed;
}
