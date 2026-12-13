/* tests/frontend/public_api.c — standalone consumer test using ONLY <msf.h>. */
#include <msf.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool str_eq(MsfString s, const char *lit) {
    size_t n = strlen(lit);
    return s.length == n && s.data != NULL && memcmp(s.data, lit, n) == 0;
}

static void test_contracts_and_errors(void) {
    /* 1. msf_result_free(NULL) is a safe no-op. */
    msf_result_free(NULL);

    /* 2. out == NULL -> MSF_ERROR_INVALID_INPUT. */
    MsfError err;
    memset(&err, 0xAB, sizeof err);
    assert(msf_analyze(msf_text("let x = 1", 9), NULL, NULL, &err) == MSF_ERROR_INVALID_INPUT);
    assert(err.status == MSF_ERROR_INVALID_INPUT);
    assert(err.message[0] != '\0');

    /* 3. MSF_INPUT_NONE -> MSF_ERROR_INVALID_INPUT and *out == NULL. */
    const MsfResult *res = (const MsfResult *)(uintptr_t)0x1;
    MsfInput bad;
    memset(&bad, 0, sizeof bad);
    assert(msf_parse(bad, NULL, &res, &err) == MSF_ERROR_INVALID_INPUT);
    assert(res == NULL);
    assert(err.status == MSF_ERROR_INVALID_INPUT);

    /* 4. Cyclic MsfInput list -> MSF_ERROR_INPUT_CYCLE. */
    MsfInput cycle[1];
    cycle[0] = msf_inputs(cycle, 1);
    res = (const MsfResult *)(uintptr_t)0x1;
    assert(msf_lex(cycle[0], NULL, &res, &err) == MSF_ERROR_INPUT_CYCLE);
    assert(res == NULL);
    assert(err.status == MSF_ERROR_INPUT_CYCLE);

    /* 5. Non-existent file & directory -> MSF_ERROR_READ. */
    assert(msf_analyze(msf_file("/nonexistent/msf_test_missing.swift"), NULL, &res, &err) == MSF_ERROR_READ);
    assert(res == NULL);
    assert(err.status == MSF_ERROR_READ);
    assert(err.message[0] != '\0');

    assert(msf_analyze(msf_directory("/nonexistent/msf_test_dir"), NULL, &res, &err) == MSF_ERROR_READ);
    assert(res == NULL);
    assert(err.status == MSF_ERROR_READ);
    assert(strcmp(err.path, "/nonexistent/msf_test_dir") == 0);

    /* 6. Successful call clears MsfError. */
    memset(&err, 0x55, sizeof err);
    assert(msf_lex(msf_text("let x = 1", 9), NULL, &res, &err) == MSF_OK);
    assert(res != NULL);
    assert(err.status == MSF_OK);
    assert(err.path[0] == '\0');
    assert(err.message[0] == '\0');
    assert(res->stage == MSF_STAGE_LEX);
    assert(res->file_count == 1);
    assert(res->files[0].status == MSF_FILE_LEXED);
    assert(res->files[0].semantic == NULL);
    assert(res->files[0].tokens.count > 0);
    assert(str_eq(msf_token_text(&res->files[0], 0), "let"));
    assert(res->files[0].tokens.items[0].kind == SWIFTK_keyword);
    msf_result_free(res);
}

static void test_parse_and_branches(void) {
    const char *src =
        "#if DEBUG\n"
        "func greet(_ name: String) -> Int { return 42 }\n"
        "#else\n"
        "func hidden() {}\n"
        "#endif\n";

    const char *flags[] = { "DEBUG" };
    MsfOptions opts;
    memset(&opts, 0, sizeof opts);
    opts.config_flags = flags;
    opts.config_flag_count = 1;
    opts.config_policy = MSF_CONFIG_UNKNOWN_FALSE;

    const MsfResult *res = NULL;
    MsfError err;
    assert(msf_parse(msf_named_text("greet.swift", src, strlen(src)), &opts, &res, &err) == MSF_OK);
    assert(res->stage == MSF_STAGE_PARSE);
    assert(res->file_count == 1);
    const MsfFile *f = &res->files[0];
    assert(f->status == MSF_FILE_PARSED);
    assert(f->semantic == NULL);
    assert(f->syntax.root >= 0);
    assert(f->branch_count == 1);
    assert(f->branches[0].taken == 0);

    /* Verify SWIFTN_Func node exists and msf_node_span works. */
    bool found_func = false;
    for (size_t i = 0; i < f->syntax.node_count; i++) {
        if (f->syntax.nodes[i].kind == SWIFTN_Func) {
            MsfSpan sp;
            assert(msf_node_span(f, (uint32_t)i, &sp));
            assert(sp.start_line == 2);
            assert(sp.end > sp.start);
            found_func = true;
        }
    }
    assert(found_func);
    msf_result_free(res);

    /* Syntax error returns MSF_OK with parser error diagnostics. */
    const char *broken = "func broken( {";
    assert(msf_parse(msf_text(broken, strlen(broken)), NULL, &res, NULL) == MSF_OK);
    assert(res->error_count > 0);
    assert(res->files[0].status == MSF_FILE_PARSED ||
           res->files[0].status == MSF_FILE_PARSE_FAILED);
    msf_result_free(res);
}

static void test_multimodule_and_directory(void) {
    MsfInput inputs[] = {
        msf_module("Shapes", msf_directory("tests/frontend/Shapes")),
        msf_module("App", msf_directory("tests/frontend/App")),
    };
    const MsfResult *res = NULL;
    MsfError err;
    assert(msf_analyze(msf_inputs(inputs, 2), NULL, &res, &err) == MSF_OK);
    assert(res->stage == MSF_STAGE_ANALYZE);
    assert(res->file_count >= 2);
    for (size_t i = 0; i < res->file_count; i++) {
        assert(res->files[i].module != NULL);
        assert(res->files[i].status == MSF_FILE_ANALYZED);
        assert(res->files[i].semantic != NULL);
    }

    /* diagnostics_only keeps MSF_FILE_ANALYZED but sets semantic == NULL. */
    msf_result_free(res);
    MsfOptions diag_only;
    memset(&diag_only, 0, sizeof diag_only);
    diag_only.diagnostics_only = true;
    assert(msf_analyze(msf_inputs(inputs, 2), &diag_only, &res, &err) == MSF_OK);
    for (size_t i = 0; i < res->file_count; i++) {
        assert(res->files[i].status == MSF_FILE_ANALYZED);
        assert(res->files[i].semantic == NULL);
    }
    msf_result_free(res);
}

static void test_semantic_queries(void) {
    const char *src =
        "protocol Greetable {\n"
        "    associatedtype Output\n"
        "    func greet() -> Output\n"
        "}\n"
        "struct Person: Greetable {\n"
        "    typealias Output = String\n"
        "    var name: String\n"
        "    func greet() -> String { return name }\n"
        "}\n"
        "class Base {\n"
        "    func run() -> Int { return 1 }\n"
        "}\n"
        "class Sub: Base {\n"
        "    override func run() -> Int { return 2 }\n"
        "}\n"
        "func identity<T>(_ value: T) -> T { return value }\n"
        "func makeOpaque() -> some Greetable { return Person(name: \"Ada\") }\n"
        "func demo(_ x: inout Int) {\n"
        "    let p = Person(name: \"Ada\")\n"
        "    let s = p.greet()\n"
        "    let n = identity(42)\n"
        "    let opt: Int? = n\n"
        "    x = 10\n"
        "    let f = { return x + n }\n"
        "    let _ = (s, opt, f)\n"
        "    let b: Base = Sub()\n"
        "    switch b {\n"
        "    case let sub as Sub: let _ = sub\n"
        "    default: break\n"
        "    }\n"
        "}\n";

    MsfOptions opts;
    memset(&opts, 0, sizeof opts);
    opts.parse_as_library = true;
    const MsfResult *res = NULL;
    MsfError err;
    assert(msf_analyze(msf_named_text("demo.swift", src, strlen(src)), &opts, &res, &err) == MSF_OK);
    assert(res->file_count == 1);
    const MsfFile *f = &res->files[0];
    assert(f->status == MSF_FILE_ANALYZED);
    assert(f->semantic != NULL);
    assert(f->semantic->decl_count > 0);
    assert(f->semantic->reference_count > 0);
    assert(f->semantic->decision_count > 0);
    assert(f->semantic->conformance_count > 0);
    assert(f->semantic->literal_count > 0);
    assert(f->semantic->access_count > 0);
    assert(f->semantic->capture_count > 0);
    assert(f->semantic->opaque_count > 0);
    assert(f->semantic->override_count > 0);
    assert(f->semantic->pattern_test_count > 0);

    /* Find Person and Greetable declarations. */
    MsfDeclId found[4];
    uint32_t np = msf_find_decls(res, NULL, "Person", found, 4);
    assert(np == 1);
    MsfDeclId person_id = found[0];
    assert(!msf_decl_is_none(person_id));
    assert(msf_decl_equal(person_id, person_id));
    assert(msf_decl_hash(person_id) == msf_decl_hash(person_id));

    MsfDecl person_decl;
    assert(msf_decl_get(res, person_id, &person_decl));
    assert(person_decl.kind == MSF_DECL_KIND_STRUCT);
    assert(str_eq(person_decl.name, "Person"));
    assert(person_decl.location.line == 5);

    MsfTypeDecl person_td;
    assert(msf_type_decl_get(res, person_id, &person_td));
    assert(!person_td.is_protocol);
    assert(person_td.member_count >= 2);
    assert(person_td.inherit_count == 1);
    assert(str_eq(msf_type_decl_inherit(res, person_id, 0), "Greetable"));

    /* Find Greetable protocol and verify conformance + witness. */
    uint32_t ng = msf_find_decls(res, NULL, "Greetable", found, 4);
    assert(ng == 1);
    MsfDeclId greetable_id = found[0];
    MsfTypeDecl greetable_td;
    assert(msf_type_decl_get(res, greetable_id, &greetable_td));
    assert(greetable_td.is_protocol);

    bool saw_person_conf = false;
    for (size_t i = 0; i < f->semantic->conformance_count; i++) {
        MsfConformance conf;
        assert(msf_conformance_get(f, i, &conf));
        if (msf_decl_equal(conf.type_decl, person_id) &&
            msf_decl_equal(conf.protocol_decl, greetable_id)) {
            saw_person_conf = true;
            assert(!conf.via_extension);
            assert(conf.witness_count >= 1);
            assert(conf.assoc_binding_count >= 1);
            MsfAssocBinding ab;
            assert(msf_conformance_assoc_binding(f, i, 0, &ab));
            assert(str_eq(ab.name, "Output"));
            assert(ab.known);
            char spelled[64];
            assert(msf_type_spell(ab.type, spelled, sizeof spelled) > 0);
            assert(strcmp(spelled, "String") == 0);
        }
    }
    assert(saw_person_conf);

    /* Verify generic decision + substitution (`identity(42)`). */
    bool saw_identity_sub = false;
    for (size_t i = 0; i < f->semantic->decision_count; i++) {
        MsfDecision dec;
        assert(msf_decision_get(f, i, &dec));
        if (dec.is_call && dec.substitution_count > 0 && !msf_decl_is_none(dec.chosen)) {
            MsfDecl callee;
            if (msf_decl_get(res, dec.chosen, &callee) && str_eq(callee.name, "identity")) {
                MsfSubstitution sub;
                assert(msf_decision_substitution(f, i, 0, &sub));
                assert(str_eq(sub.param_name, "T"));
                assert(sub.known);
                char spelled[64];
                assert(msf_type_spell(sub.type, spelled, sizeof spelled) > 0);
                assert(strcmp(spelled, "Int") == 0);
                saw_identity_sub = true;
            }
        }
    }
    assert(saw_identity_sub);

    /* Verify opaque underlying type (`makeOpaque() -> some Greetable` = Person). */
    MsfOpaque op;
    assert(msf_opaque_get(f, 0, &op));
    assert(op.known);
    char op_spelled[64];
    assert(msf_type_spell(op.underlying, op_spelled, sizeof op_spelled) > 0);
    assert(strcmp(op_spelled, "Person") == 0);

    /* Verify override record (`Sub.run` overrides `Base.run`). */
    MsfOverride ov;
    assert(msf_override_get(f, 0, &ov));
    assert(ov.known);
    assert(!msf_decl_is_none(ov.overridden));

    /* Verify literal, access path, capture, and pattern test. */
    bool saw_42 = false;
    for (size_t i = 0; i < f->semantic->literal_count; i++) {
        MsfLiteral lit;
        assert(msf_literal_get(f, i, &lit));
        if (lit.kind == MSF_LITERAL_NUMBER && lit.is_integer && lit.magnitude == 42) {
            saw_42 = true;
        }
    }
    assert(saw_42);

    MsfAccess acc;
    assert(msf_access_get(f, 0, &acc));
    assert(acc.step_count >= 1);
    assert(acc.steps != NULL);

    MsfCapture cap;
    assert(msf_capture_get(f, 0, &cap));
    assert(!msf_decl_is_none(cap.decl));

    MsfPatternTest pt;
    assert(msf_pattern_test_get(f, 0, &pt));
    assert(pt.kind == MSF_PATTERN_TEST_CAST);

    /* Verify decl spelling. */
    char dspell[128];
    assert(msf_decl_spell(res, person_id, false, dspell, sizeof dspell) > 0);

    msf_result_free(res);
}

static void test_parity_conversions_conformances_and_types(void) {
    const char *src =
        "protocol MyEq {\n"
        "    func isSame(_ other: Self) -> Bool\n"
        "}\n"
        "protocol HasDefault {\n"
        "    func tag() -> Int\n"
        "}\n"
        "extension HasDefault {\n"
        "    func tag() -> Int { return 7 }\n"
        "}\n"
        "struct Item: HasDefault {}\n"
        "struct Box<T> { var value: T }\n"
        "extension Box: MyEq where T: MyEq {\n"
        "    func isSame(_ other: Box<T>) -> Bool { return true }\n"
        "}\n"
        "struct Pair<A, B> { var a: A; var b: B }\n"
        "protocol SamePair {}\n"
        "extension Pair: SamePair where A == B {}\n"
        "func fnTypes(\n"
        "    _ f: @Sendable (inout Int, String) async throws -> (first: Int, second: String)\n"
        ") {\n"
        "    let x: Int = 1\n"
        "    let opt: Int? = x\n"
        "    let iuo: Int! = 2\n"
        "    let plain: Int = iuo\n"
        "    let t1: (a: Int, b: String) = (a: 1, b: \"hi\")\n"
        "    let t2: (b: String, a: Int) = t1\n"
        "    let _ = (f, opt, plain, t2)\n"
        "}\n";

    MsfOptions opts;
    memset(&opts, 0, sizeof opts);
    opts.parse_as_library = true;
    const MsfResult *res = NULL;
    MsfError err;
    assert(msf_analyze(msf_named_text("parity.swift", src, strlen(src)), &opts, &res, &err) == MSF_OK);
    const MsfFile *f = &res->files[0];
    assert(f->status == MSF_FILE_ANALYZED && f->semantic != NULL);

    /* 1. Conditional conformance (Box: MyEq where T: MyEq) + same-type (Pair: SamePair where A == B)
     *    + protocol extension default witness (Item: HasDefault). */
    MsfDeclId box_id = msf_decl_none();
    MsfDeclId pair_id = msf_decl_none();
    MsfDeclId item_id = msf_decl_none();
    assert(msf_find_decls(res, NULL, "Box", &box_id, 1) == 1);
    assert(msf_find_decls(res, NULL, "Pair", &pair_id, 1) == 1);
    assert(msf_find_decls(res, NULL, "Item", &item_id, 1) == 1);

    bool saw_box_cond = false;
    bool saw_pair_equate = false;
    bool saw_default_witness = false;
    for (size_t i = 0; i < f->semantic->conformance_count; i++) {
        MsfConformance conf;
        assert(msf_conformance_get(f, i, &conf));
        if (msf_decl_equal(conf.type_decl, box_id) && conf.via_extension) {
            assert(conf.condition_count == 1);
            MsfGenericCondition gc;
            assert(msf_conformance_condition(f, i, 0, &gc));
            assert(str_eq(gc.param_name, "T"));
            assert(str_eq(gc.bound_name, "MyEq"));
            assert(conf.witness_count >= 1);
            assert(conf.witnesses[0].status == MSF_WITNESS_FOUND);
            assert(!conf.witnesses[0].from_protocol_extension);
            saw_box_cond = true;
        }
        if (msf_decl_equal(conf.type_decl, pair_id) && conf.via_extension) {
            assert(conf.equate_count == 1);
            MsfGenericEquate eq;
            assert(msf_conformance_equate(f, i, 0, &eq));
            assert(str_eq(msf_type_name(eq.left), "A"));
            assert(str_eq(msf_type_name(eq.right), "B"));
            saw_pair_equate = true;
        }
        if (msf_decl_equal(conf.type_decl, item_id)) {
            for (size_t w = 0; w < conf.witness_count; w++) {
                if (conf.witnesses[w].status == MSF_WITNESS_FOUND &&
                    conf.witnesses[w].from_protocol_extension) {
                    saw_default_witness = true;
                }
            }
        }
    }
    assert(saw_box_cond);
    assert(saw_pair_equate);
    assert(saw_default_witness);

    /* 2. Conversions: UNWRAP (Int -> Int?), IUO (Int! -> Int), REORDER (tuple). */
    bool saw_unwrap = false;
    bool saw_iuo = false;
    bool saw_reorder = false;
    for (size_t i = 0; i < f->semantic->conversion_count; i++) {
        MsfConversion conv;
        assert(msf_conversion_get(f, i, &conv));
        if (conv.kind == MSF_CONVERSION_UNWRAP && conv.converts == MSF_YES && conv.known) {
            saw_unwrap = true;
        }
        if (conv.kind == MSF_CONVERSION_IUO && conv.converts == MSF_YES && conv.known) {
            saw_iuo = true;
        }
        if (conv.kind == MSF_CONVERSION_REORDER && conv.reorder_source_count == 2 &&
            conv.reorder_sources[0] == 1 && conv.reorder_sources[1] == 0) {
            saw_reorder = true;
        }
    }
    assert(saw_unwrap);
    assert(saw_iuo);
    assert(saw_reorder);

    /* 3. Structural function & tuple type queries (effects, @Sendable, inout, labels). */
    MsfDeclId fn_id = msf_decl_none();
    assert(msf_find_decls(res, NULL, "fnTypes", &fn_id, 1) == 1);
    MsfParam p0;
    assert(msf_decl_param(res, fn_id, 0, &p0));
    assert(msf_type_kind(p0.type) == MSF_TYPE_FUNCTION);

    MsfFunctionTypeInfo fi;
    assert(msf_type_function_info(p0.type, &fi));
    assert(fi.is_sendable);
    assert((fi.effects & MSF_EFFECT_ASYNC) != 0);
    assert((fi.effects & MSF_EFFECT_THROWS) != 0);
    assert(fi.param_count == 2);

    uint32_t p0_flags = 0;
    MsfType fp0 = msf_type_function_param(p0.type, 0, &p0_flags);
    assert((p0_flags & MSF_TYPE_PARAM_FLAG_MARKED) != 0);
    assert(str_eq(msf_type_name(fp0), "Int"));
    assert(str_eq(msf_type_function_param_words(p0.type, 0, false), "inout"));

    assert(msf_type_kind(fi.result) == MSF_TYPE_TUPLE);
    assert(msf_type_arg_count(fi.result) == 2);
    assert(str_eq(msf_type_tuple_label(fi.result, 0), "first"));
    assert(str_eq(msf_type_tuple_label(fi.result, 1), "second"));

    msf_result_free(res);
}

int main(void) {
    test_contracts_and_errors();
    test_parse_and_branches();
    test_multimodule_and_directory();
    test_semantic_queries();
    test_parity_conversions_conformances_and_types();
    printf("public_api: ALL TESTS PASSED\n");
    return 0;
}
