/*
 * twins.c
 *
 * The types a property wrapper gives (the rules' `twins`). A declaration written with an
 * attribute whose type wraps it (`@Box var x: Int`) has twins: implicit declarations named by the
 * rule's prefixes, `_x` the wrapper itself (a Box) and `$x` the wrapper's member the rule's
 * `member` names (`projectedValue`). This file works out
 *
 *   - a twin's type (twin_type): the wrapper's type, or its `member`'s;
 *   - the type of a wrapped declaration that writes none (held_type: `@Counter var n = 1` is of
 *     the type of what holds Counter's value, the rule's `value` member `wrappedValue`);
 *   - whether a target is a twin (is_twin), and the facts a use of one has (twin_facts);
 *   - the record of each wrapped declaration (keep_wrappers: MsfSemaResult.wrappers).
 *
 * Which attribute is the wrapper: the first whose type holds the declaration's value, that is,
 * has the rule's `value` member or an initializer taking a parameter so labeled (`@MainActor @Box
 * var x`: Box). A generic wrapper written without arguments (`@Box var x = 1` of `Box<T>`) gets a
 * new variable for each, and the type of what holds its value is unified with the declaration's
 * value. So these functions infer: the types they make and the bindings unify makes stay, and no
 * trial undoes them. When a later attribute holds the value too, the value is that one's
 * (`@Box @Other var x = 1` is a Box of Other): the first's arguments are not known, and there is
 * no type.
 *
 * A declaration outside the file (a place: MSF_SEMA_PLACE | i, of another file of the module or of
 * a module it sees; "another file's" below) has no node to read its attributes from. The summary
 * its file left (ModuleDecl.rule, .attributes made by twin_attributes, .wrapped) takes the node's
 * place, and the wrapper is chosen by the same rule (attribute_wrapper_type for the file's,
 * place_wrapper_type for another file's).
 *
 * The rules say the attribute kind, the members and the prefixes; nothing here is Swift's. The
 * lookups are names.c's and choose.c's (target_type, members_on); a declaration's type is
 * visit.c's (decl_type asks twin_type and held_type first). twin_attributes is here only because
 * it reads attributes as this file does: it runs before solving (walk.c), for the summary.
 */

#include "internal.h"


/*
 * The type an attribute node names (`@Box<Int>`, `@Outer.Wrapper`): its name leaves joined by
 * dots, the types of its `arguments` kid as the type's arguments. None when it names no type (a
 * word: `@objc`), or when memory ran out for the arguments. `chains` may be NULL (before solving:
 * twin_attributes).
 */
static MsfSemaTy attribute_ty(Bind *bind, const Chains *chains, uint32_t attribute) {
    const MsfParserNode *attribute_node = node(bind, attribute);
    uint32_t name = MSF_SEMA_NO_NAME;
    uint32_t arguments = UINT32_MAX;

    for (uint32_t i = 0; i < attribute_node->nkids; i++) {
        uint32_t part = kid(bind, attribute_node, i), leaf_name;

        if (node_has_kind_flag(bind, node(bind, part)->kind, MSF_SEMA_NK_ARGUMENTS)) {
            arguments = part;
        } else if (!word_leaf(bind, part) && name_leaf(bind, part, &leaf_name)) {
            name = name == MSF_SEMA_NO_NAME ? leaf_name : dotted_name(bind, name, leaf_name);
        }
    }

    if (name == MSF_SEMA_NO_NAME) {
        return ty_none();
    }

    MsfSemaTy type = ty_nominal(name);
    const MsfParserNode *arguments_node = arguments == UINT32_MAX ? NULL : node(bind, arguments);
    TyBuf args = { 0 };

    for (uint32_t i = 0; arguments_node && i < arguments_node->nkids; i++) {
        if (!ty_buf_push(
                &args, type_node_ty(bind, chains, kid(bind, arguments_node, i), 1),
                &bind->out->out_of_memory
            )) {
            ty_buf_free(&args);
            return ty_none();
        }
    }

    bool ok = !args.count || set_args(bind, &type, ty_buf_cdata(&args), args.count);
    ty_buf_free(&args);
    return ok ? type : ty_none();
}


/*
 * The declaration a wrapper wraps (`x` of `@Box var x`), whose value the wrapper must hold: one
 * of the file's, or one of another file's, known only by the type its summary says it writes.
 */
typedef struct {
    uint32_t decl;     /* the file's declaration (out->decls); NONE: another file's */
    MsfSemaTy summary; /* another file's: the type it writes (ModuleDecl.wrapped); none: none */
} WrappedDecl;


/*
 * The type the wrapped declaration gives its value, which the wrapper's value member must take:
 * the type it writes (`var x: Int`), with type_params put for its parameters; or, typed by its
 * value (`var x = 1`), its type as decl_type makes it, which visits the value and makes its
 * constraints. NONE: it writes no type and has no value.
 */
static uint32_t declared_value_type(Solver *solver, WrappedDecl wrapped, TypeParamMap *type_params) {
    Bind *bind = solver->bind;
    uint32_t decl = wrapped.decl;

    if (decl == NONE) {
        return wrapped.summary.kind == MSF_SEMA_TY_NONE
                   ? NONE
                   : instantiate_type(solver, wrapped.summary, type_params, 0);
    }

    const MsfSemaTyped *typed = typed_rule(bind, &bind->out->decls[decl]);

    if (typed && typed->how == MSF_SEMA_TYPED_TYPE) {
        MsfSemaTy said = ty_of_target(bind, solver->chains, decl, 1);
        return said.kind == MSF_SEMA_TY_NONE ? NONE : instantiate_type(solver, said, type_params, 0);
    }

    bool typed_by_value = typed && typed->how == MSF_SEMA_TYPED_EXPR &&
                          bind->out->decls[decl].typed_node != UINT32_MAX;

    if (typed_by_value) {
        return decl_type(solver, decl, 1);
    }

    return NONE;
}


/*
 * The member of the wrapper type that the rule's spelling names (`wrappedValue`), when it has
 * exactly one of that name and its members are all known. NONE: none, several, the set is open,
 * or memory ran out.
 */
static uint32_t one_member(Solver *solver, uint32_t wrapper, MsfSemaList spelling) {
    Bind *bind = solver->bind;
    uint32_t name = spelling_name(bind, spelling, 0);
    U32Buf targets = { 0 };
    bool open, meta;

    if (name == UINT32_MAX) {
        return NONE;
    }

    uint32_t count = members_on(solver, wrapper, name, NONE, &targets, &open, &meta);
    uint32_t result = count == 1 && !open ? u32_buf_cdata(&targets)[0] : NONE;
    u32_buf_free(&targets);
    return result;
}


/*
 * The type of that one member (one_member), as a value of the wrapper type sees it: target_type,
 * not called (`projectedValue` of `Box<$0>`). NONE: no one member.
 */
static uint32_t member_type(Solver *solver, uint32_t wrapper, MsfSemaList spelling) {
    uint32_t member = one_member(solver, wrapper, spelling);

    return member == NONE ? NONE : target_type(solver, member, wrapper, false, NONE, NULL);
}


/*
 * The type of the parameter labeled `spelling` that the wrapper type's initializers take
 * (`init(wrappedValue: Value)` of `Published<$0>`: $0), as a value of the type sees it. NONE: no
 * initializer takes one, two take ones of different types, the type's initializers are not all
 * known, or memory ran out.
 *
 * Each initializer is probed in a `SolverTrial` so unrelated initializers (e.g. a constrained
 * extension `init(other:)` that does not take `spelling`) discard their types and constraints
 * rather than leaking them into the solver. On failure (`open`, conflict, or none found), the
 * outer trial discards all work.
 */
static uint32_t initializer_parameter_type(Solver *solver, uint32_t wrapper, MsfSemaList spelling) {
    Bind *bind = solver->bind;
    uint32_t label = spelling_name(bind, spelling, 0);
    U32Buf targets = { 0 };
    bool open, meta;

    if (label == UINT32_MAX) {
        return NONE;
    }

    SolverTrial outer;
    if (!solver_trial_begin(solver, &outer)) {
        return NONE;
    }

    uint32_t metatype = make_type(solver, TYPE_METATYPE, 0, &wrapper, 1);
    uint32_t count = members_on(solver, metatype, initializer_name(bind), NONE, &targets, &open, &meta);
    const uint32_t *target_items = u32_buf_cdata(&targets);
    uint32_t found = NONE;

    ParamBuf params = { 0 };
    for (uint32_t k = 0; k < count && !open; k++) {
        SolverTrial cand_trial;
        if (!solver_trial_begin(solver, &cand_trial)) {
            solver_trial_discard(solver, &outer);
            param_buf_free(&params);
            u32_buf_free(&targets);
            return NONE;
        }

        uint32_t function = target_type(solver, target_items[k], metatype, true, NONE, &params);
        const MsfSemaParam *param_items = param_buf_cdata(&params);
        bool keep = false;

        for (uint32_t i = 0; function != NONE && i < params.count; i++) {
            if (param_items[i].label != label) {
                continue;
            }

            uint32_t type = type_arg(solver, follow_bindings(solver, function), i);
            bool another_type =
                found != NONE && follow_bindings(solver, found) != follow_bindings(solver, type);

            if (another_type) {
                solver_trial_discard(solver, &cand_trial);
                solver_trial_discard(solver, &outer);
                param_buf_free(&params);
                u32_buf_free(&targets);
                return NONE;
            }

            if (found == NONE) {
                found = type;
                keep = true;
            }
        }

        if (keep) {
            solver_load_callee(solver, &cand_trial.callee);
            solver_trial_commit(solver, &cand_trial);
        } else {
            solver_trial_discard(solver, &cand_trial);
        }
    }

    param_buf_free(&params);
    u32_buf_free(&targets);
    if (open || found == NONE) {
        solver_trial_discard(solver, &outer);
        return NONE;
    }

    solver_load_callee(solver, &outer.callee);
    solver_trial_commit(solver, &outer);
    return found;
}


/*
 * The type of what holds the wrapped value in the wrapper type (the rule's `value`): its member
 * of that name, or, with none, the parameter so labeled that its initializers take (a wrapper
 * that keeps its value elsewhere than in a member: `Published`). NONE: neither is known.
 */
static uint32_t value_holder_type(Solver *solver, uint32_t wrapper, MsfSemaList spelling) {
    if (one_member(solver, wrapper, spelling) != NONE) {
        return member_type(solver, wrapper, spelling);
    }

    return initializer_parameter_type(solver, wrapper, spelling);
}


/*
 * The wrapper type an attribute's type makes, as a value: as written (`@Box<Int>`), or, when it
 * is generic and writes no arguments (`@Box`), with a new variable for each of its parameters
 * (*arguments_inferred: the declaration's value is to tell them).
 */
static uint32_t make_wrapper_type(
    Solver *solver,
    MsfSemaTy written,
    TypeParamMap *type_params,
    bool *arguments_inferred
) {
    uint32_t count = params_of(solver->bind, written.name, NULL);

    *arguments_inferred = !written.nargs && count > 0;

    if (!*arguments_inferred) {
        return instantiate_type(solver, written, type_params, 0);
    }

    U32Buf args = { 0 };
    if (!u32_buf_reserve(&args, count, &solver->out_of_memory)) {
        return solver->error_type;
    }
    uint32_t *arg_items = u32_buf_data(&args);
    for (uint32_t i = 0; i < count; i++) {
        arg_items[i] = new_variable(solver);
    }

    uint32_t made = make_type(solver, TYPE_NOMINAL, written.name, arg_items, count);
    u32_buf_free(&args);
    return made;
}


/*
 * Whether the wrapper type holds the declaration's value: it has what the rule's `value` names
 * (value_holder_type; any wrapper does when the rule names none). When its arguments are to be
 * inferred, this is where: the holder's type is unified with the type the declaration gives its
 * value, and the answer is false when it gives none or they do not unify. The bindings unify
 * makes stay, also when it fails.
 */
static bool infer_held_value(
    Solver *solver,
    const MsfSemaTwins *rule,
    uint32_t wrapper,
    WrappedDecl wrapped,
    bool arguments_inferred,
    TypeParamMap *type_params
) {
    if (!rule->value.n) {
        return true;
    }

    uint32_t held = value_holder_type(solver, wrapper, rule->value);

    if (held == NONE) {
        return false;
    }

    if (!arguments_inferred) {
        return true;
    }

    uint32_t value = declared_value_type(solver, wrapped, type_params);

    return value != NONE && unify(solver, held, value, 0);
}


/*
 * The wrapper type the attribute's type `written` makes, when it holds the declaration's value
 * (infer_held_value). A generic one written without arguments is made with new variables, which
 * the value infers, only when `infer`; else it is none. NONE: `written` is none, or not a
 * wrapper of the value. *arguments_inferred: whether its arguments were inferred; left as it was
 * when `written` is none or, not inferring, generic without arguments.
 */
static uint32_t infer_wrapper_type(
    Solver *solver,
    const MsfSemaTwins *rule,
    MsfSemaTy written,
    WrappedDecl wrapped,
    bool infer,
    TypeParamMap *type_params,
    bool *arguments_inferred
) {
    Bind *bind = solver->bind;

    if (written.kind == MSF_SEMA_TY_NONE ||
        (!infer && !written.nargs && params_of(bind, written.name, NULL))) {
        return NONE;
    }

    uint32_t wrapper = make_wrapper_type(solver, written, type_params, arguments_inferred);

    return infer_held_value(solver, rule, wrapper, wrapped, *arguments_inferred, type_params)
               ? wrapper
               : NONE;
}


/*
 * Whether a later attribute's type `written` holds the declaration's value too, its arguments
 * inferred (infer_wrapper_type). Runs inside a discarded SolverTrial so speculative unification
 * does not leak into later wrapper or overload candidates.
 */
static bool infer_wrapper_type_too(
    Solver *solver,
    const MsfSemaTwins *rule,
    MsfSemaTy written,
    WrappedDecl wrapped,
    const TypeParamMap *type_params
) {
    SolverTrial scope;
    if (!solver_trial_begin(solver, &scope)) {
        return false;
    }
    TypeParamMap scratch;
    if (!type_param_map_clone(solver, &scratch, type_params)) {
        solver_trial_discard(solver, &scope);
        return false;
    }
    bool arguments_inferred;
    uint32_t wrapper =
        infer_wrapper_type(solver, rule, written, wrapped, true, &scratch, &arguments_inferred);
    type_param_map_free(&scratch);
    solver_trial_discard(solver, &scope);

    return wrapper != NONE;
}


/*
 * The wrapper of a declaration of the file: the type that the first attribute of its declaring
 * node `declaring` (a kid of the rule's `when` kind) makes and that holds its value
 * (infer_wrapper_type, inferring only when `infer`). NONE: no attribute does; or its arguments
 * were inferred and a later attribute holds the value too (the value is then that one's, and the
 * first's arguments are not known). place_wrapper_type chooses the same way for another file's.
 */
static uint32_t attribute_wrapper_type(
    Solver *solver,
    const MsfSemaTwins *rule,
    uint32_t decl,
    uint32_t declaring,
    bool infer,
    TypeParamMap *type_params
) {
    Bind *bind = solver->bind;
    const MsfParserNode *with_attributes = node(bind, declaring);
    WrappedDecl wrapped = { decl, ty_none() };

    for (uint32_t i = 0; i < with_attributes->nkids; i++) {
        uint32_t attribute = kid(bind, with_attributes, i);
        MsfSemaTy written = node(bind, attribute)->kind == rule->when
                                ? attribute_ty(bind, solver->chains, attribute)
                                : ty_none();
        bool arguments_inferred;
        uint32_t wrapper = infer_wrapper_type(
            solver, rule, written, wrapped, infer, type_params, &arguments_inferred
        );

        if (wrapper == NONE) {
            continue;
        }

        for (uint32_t later = i + 1; arguments_inferred && later < with_attributes->nkids; later++) {
            uint32_t next = kid(bind, with_attributes, later);

            if (node(bind, next)->kind == rule->when &&
                infer_wrapper_type_too(
                    solver, rule, attribute_ty(bind, solver->chains, next), wrapped, type_params
                )) {
                return NONE;
            }
        }

        return wrapper;
    }

    return NONE;
}


/*
 * The node that declares the file's declaration with its attributes: the nearest node of the
 * rule's kind around the declaration's leaf, short of any scope opened on the way (a closure in
 * its value is not it). UINT32_MAX: none, or it has no kid of the rule's `when` kind (when the
 * rule has one).
 */
static uint32_t declaring_node(const Bind *bind, const MsfSemaTwins *rule, uint32_t decl) {
    uint32_t leaf = bind->out->decls[decl].node;
    if (leaf == UINT32_MAX) {
        return UINT32_MAX;
    }
    for (uint32_t at = bind->parent[leaf]; at != UINT32_MAX; at = bind->parent[at]) {
        if (node(bind, at)->kind == rule->node) {
            return rule->when < 0 || has_kid_of_kind(bind, node(bind, at), rule->when) ? at : UINT32_MAX;
        }

        if (bind->opened[at] >= 0) {
            break;
        }
    }

    return UINT32_MAX;
}


/*
 * What a declaration of another file (a place) left for its wrapper, its types imported into the
 * file's table.
 */
typedef struct {
    const MsfSemaTwins *rule; /* the twins rule (ModuleDecl.rule) */
    MsfSemaTy attributes;     /* the attribute types written, as one type's arguments, in order */
    MsfSemaTy wrapped;        /* the type the wrapped declaration writes (ModuleDecl.wrapped); none */
    bool twin;                /* the place is a twin; else the declaration the twins are of */
} PlaceWrapper;


/*
 * The declaration of another file that a place is (*module: its module). NULL: the place is a
 * module's name, not a declaration.
 */
static const ModuleDecl *place_decl(const Bind *bind, uint32_t place, const MsfModule **module) {
    const PlaceFrom *from = &bind->place_from.v[msf_sema_place_index(place)];

    if (from->from == FROM_MODULE) {
        return NULL;
    }

    *module = bind->universe[from->module];
    return module_decl_at(*module, from->from, from->index);
}


/*
 * The wrapper summary of a place, into *wrapper. False: it has none (no rule, no attributes), it
 * is a wrapped declaration that writes its type (nothing to infer), or memory ran out importing
 * the types.
 */
static bool place_wrapper(Bind *bind, uint32_t place, PlaceWrapper *wrapper) {
    const MsfModule *module;
    const ModuleDecl *decl = place_decl(bind, place, &module);

    if (!decl || !decl->rule || decl->attributes_ty == 0 ||
        (!decl->twin && decl->type.kind != MSF_SEMA_TY_NONE)) {
        return false;
    }

    wrapper->rule = &bind->rules->twins[decl->rule - 1]; /* ModuleDecl.rule is kept + 1 */
    wrapper->attributes = module_decl_attributes(module, decl);
    wrapper->wrapped = module_decl_wrapped(module, decl);
    wrapper->twin = decl->twin;

    return import_ty(bind, module, &wrapper->attributes, 0) &&
           (wrapper->wrapped.kind == MSF_SEMA_TY_NONE || import_ty(bind, module, &wrapper->wrapped, 0));
}


/* The type the summary's i-th attribute names. */
static MsfSemaTy attribute_written(const Solver *solver, const PlaceWrapper *wrapper, uint32_t i) {
    return solver->bind->out->tyargs[wrapper->attributes.args + i];
}


/*
 * The wrapper of another file's declaration: the type that the first of the summary's attributes
 * makes and that holds the declaration's value, chosen as attribute_wrapper_type chooses (its
 * arguments inferred only for a twin). NONE: none does, or a later one holds the value too.
 */
static uint32_t
place_wrapper_type(Solver *solver, const PlaceWrapper *wrapper, TypeParamMap *type_params) {
    WrappedDecl wrapped = { NONE, wrapper->wrapped };

    for (uint32_t i = 0; i < wrapper->attributes.nargs; i++) {
        bool arguments_inferred;
        uint32_t wrapper_type = infer_wrapper_type(
            solver, wrapper->rule, attribute_written(solver, wrapper, i), wrapped, wrapper->twin,
            type_params, &arguments_inferred
        );

        if (wrapper_type == NONE) {
            continue;
        }

        for (uint32_t later = i + 1; arguments_inferred && later < wrapper->attributes.nargs; later++) {
            if (infer_wrapper_type_too(
                    solver, wrapper->rule, attribute_written(solver, wrapper, later), wrapped,
                    type_params
                )) {
                return NONE;
            }
        }

        return wrapper_type;
    }

    return NONE;
}


/*
 * The type of another file's declaration that its wrapper gives: of a twin, the wrapper or its
 * `member`; of a wrapped declaration that writes no type, what holds its value. NONE: no wrapper
 * summary, no wrapper, or not known.
 */
static uint32_t place_type_from_wrapper(Solver *solver, uint32_t place, TypeParamMap *type_params) {
    PlaceWrapper wrapper;

    if (!place_wrapper(solver->bind, place, &wrapper)) {
        return NONE;
    }

    uint32_t wrapper_type = place_wrapper_type(solver, &wrapper, type_params);

    if (wrapper_type == NONE) {
        return NONE;
    }

    if (!wrapper.twin) {
        return value_holder_type(solver, wrapper_type, wrapper.rule->value);
    }

    return wrapper.rule->member.n ? member_type(solver, wrapper_type, wrapper.rule->member)
                                  : wrapper_type;
}


/*
 * The wrapper of the file's twin `twin`, made by `rule`: the type its declaration's attributes
 * make (attribute_wrapper_type), its arguments inferred from the declaration's value. NONE: no
 * declaring node with the rule's attribute, or no wrapper.
 */
static uint32_t
twin_wrapper_type(Solver *solver, uint32_t twin, const MsfSemaTwins *rule, TypeParamMap *type_params) {
    const MsfDecl *decl = &solver->bind->out->decls[twin];
    uint32_t declaring = declaring_node(solver->bind, rule, twin);

    return declaring == UINT32_MAX
               ? NONE
               : attribute_wrapper_type(solver, rule, decl->twin_of, declaring, true, type_params);
}


/*
 * The twins rule that made a twin of the file (MsfDecl.twin_rule, kept + 1); NULL: the declaration
 * is no twin.
 */
static const MsfSemaTwins *twins_rule_of(const Bind *bind, const MsfDecl *decl) {
    return decl->twin_rule ? &bind->rules->twins[decl->twin_rule - 1] : NULL;
}


/*
 * The type a wrapper gives a target, as a use of it sees it (type_params put for the type's
 * parameters):
 *
 *   - a twin of the file: the wrapper (`_x`), or the wrapper's member the rule names (`$x`);
 *   - another file's declaration: the same of a twin, and of a wrapped declaration that writes
 *     no type, what holds its value (place_type_from_wrapper).
 *
 * NONE: the file's declaration is no twin, or the type is not known. It infers (see the top of
 * the file): the types made and the bindings stay.
 */
uint32_t twin_type(Solver *solver, uint32_t twin, TypeParamMap *type_params) {
    if (msf_sema_is_place(twin)) {
        return place_type_from_wrapper(solver, twin, type_params);
    }

    const MsfDecl *decl = &solver->bind->out->decls[twin];
    const MsfSemaTwins *rule = twins_rule_of(solver->bind, decl);

    if (!rule) {
        return NONE;
    }

    uint32_t wrapper = twin_wrapper_type(solver, twin, rule, type_params);

    return wrapper == NONE || !rule->member.n ? wrapper : member_type(solver, wrapper, rule->member);
}


/*
 * Whether the target is a twin (`$x`, `_x`), the file's or another file's. MSF_SEMA_OUTSIDE is
 * not.
 */
bool is_twin(const Bind *bind, uint32_t target) {
    if (target == MSF_SEMA_OUTSIDE) {
        return false;
    }

    if (!msf_sema_is_place(target)) {
        return bind->out->decls[target].twin;
    }

    const MsfModule *module;
    const ModuleDecl *decl = place_decl(bind, target, &module);

    return decl && decl->twin;
}


/*
 * The facts of another file's twin (twin_facts): of a `member` twin, the member's; else the
 * twin's own. Its wrapper is made with an empty map.
 */
static bool place_twin_facts(Solver *solver, uint32_t twin, MsfSemaFacts *facts) {
    Bind *bind = solver->bind;
    PlaceWrapper wrapper;

    if (!place_wrapper(bind, twin, &wrapper) || !wrapper.twin) {
        return false;
    }

    if (!wrapper.rule->member.n) {
        return facts_of_target(bind, twin, facts);
    }

    TypeParamMap plain = { 0 };
    uint32_t wrapper_type = place_wrapper_type(solver, &wrapper, &plain);
    type_param_map_free(&plain);
    uint32_t member =
        wrapper_type == NONE ? NONE : one_member(solver, wrapper_type, wrapper.rule->member);

    return member != NONE && facts_of_target(bind, member, facts);
}


/*
 * The facts a use of the twin has, into *facts: of a twin that is the wrapper's member (`$x`),
 * that member's; else its declaration's (the file's) or its own (another file's). False: not a
 * twin of a rule, or not known. For a member twin it makes the wrapper as twin_type does,
 * inferring its arguments for good.
 */
bool twin_facts(Solver *solver, uint32_t twin, MsfSemaFacts *facts) {
    Bind *bind = solver->bind;

    if (msf_sema_is_place(twin)) {
        return place_twin_facts(solver, twin, facts);
    }

    const MsfDecl *decl = &bind->out->decls[twin];
    const MsfSemaTwins *rule = twins_rule_of(bind, decl);

    if (!rule) {
        return false;
    }

    if (!rule->member.n) {
        return facts_of_target(bind, decl->twin_of, facts);
    }

    TypeParamMap plain = written_at(decl->node);
    uint32_t wrapper = twin_wrapper_type(solver, twin, rule, &plain);
    type_param_map_free(&plain);
    uint32_t member = wrapper == NONE ? NONE : one_member(solver, wrapper, rule->member);

    return member != NONE && facts_of_target(bind, member, facts);
}


/*
 * The summary of a declaration's attributes that another file's use of its twins reads
 * (ModuleDecl.attributes): the types the kids of kind `when` of its declaring node name, as the
 * arguments of one type named `name`. None: no attribute names a type, or memory ran out. Made
 * while binding, before any solving (walk.c).
 */
MsfSemaTy twin_attributes(Bind *bind, uint32_t declaring, int32_t when, uint32_t name) {
    const MsfParserNode *with_attributes = node(bind, declaring);
    TyBuf written = { 0 };

    for (uint32_t i = 0; i < with_attributes->nkids; i++) {
        uint32_t attribute = kid(bind, with_attributes, i);
        MsfSemaTy type =
            node(bind, attribute)->kind == when ? attribute_ty(bind, NULL, attribute) : ty_none();

        if (type.kind != MSF_SEMA_TY_NONE) {
            if (!ty_buf_push(&written, type, &bind->out->out_of_memory)) {
                ty_buf_free(&written);
                return ty_none();
            }
        }
    }

    MsfSemaTy list = ty_nominal(name);
    bool ok = written.count && set_args(bind, &list, ty_buf_cdata(&written), written.count);
    ty_buf_free(&written);
    return ok ? list : ty_none();
}


/*
 * The type of a declaration of the file that writes none and is wrapped by an attribute whose
 * type holds its value (a rule with a `value`): the type of what holds it (`@Counter var n = 1`:
 * Counter's `wrappedValue`'s), type_params put for the type's parameters. Only a wrapper written
 * with its arguments, or not generic, gives one: nothing is inferred here, since the type made is
 * the one the value is to be typed by. NONE: an implicit declaration, or no such wrapper.
 *
 * The attribute must be on the node right above the declaration's binding (leaf, binding,
 * declaring node: `@Counter var n = 1`), not further out.
 */
uint32_t held_type(Solver *solver, uint32_t decl, TypeParamMap *type_params) {
    Bind *bind = solver->bind;
    const MsfDecl *declared = &bind->out->decls[decl];
    uint32_t binding = declared->node == UINT32_MAX ? UINT32_MAX : bind->parent[declared->node];

    if (declared->implicit) {
        return NONE;
    }

    for (uint32_t idx = 0; idx < bind->rules->nvalue_twins; idx++) {
        const MsfSemaTwins *rule = &bind->rules->twins[bind->rules->value_twins[idx]];
        uint32_t declaring = declaring_node(bind, rule, decl);
        bool right_above = declaring != UINT32_MAX && binding != UINT32_MAX &&
                           bind->parent[binding] == declaring;
        uint32_t wrapper =
            right_above ? attribute_wrapper_type(solver, rule, decl, declaring, false, type_params)
                        : NONE;
        uint32_t held = wrapper == NONE ? NONE : value_holder_type(solver, wrapper, rule->value);

        if (held != NONE) {
            return held;
        }
    }

    return NONE;
}


/* ============================================================
 * THE WRAPPED DECLARATIONS, KEPT (MSF_SEMA_DECISIONS)
 * ============================================================ */

/*
 * The count of initializers labeled_initializer gives when it does not know it (the type's
 * initializers are not all known), and the one keep_storage starts with when it does not count
 * them (no value written). Either way it is not 0: the storage is not said to be made by the
 * wrapper's memberwise initializer.
 */
#define INITIALIZERS_NOT_COUNTED UINT32_MAX


/*
 * Whether the declaration has a value written (`= 3`): its declaring node has the field of a
 * `typed … expr` rule of its kind.
 */
static bool value_written(const Bind *bind, uint32_t decl) {
    uint32_t leaf = bind->out->decls[decl].node;
    uint32_t declaring = leaf == UINT32_MAX ? UINT32_MAX : bind->parent[leaf];

    if (declaring == UINT32_MAX) {
        return false;
    }

    for (int32_t r = msf_sema_chain_first(&bind->rules->by_typed, node(bind, declaring)->kind);
         r >= 0; r = bind->rules->by_typed.next[r]) {
        const MsfSemaTyped *rule = &bind->rules->typeds[r];

        if (rule->how == MSF_SEMA_TYPED_EXPR &&
            kid_in(bind, node(bind, declaring), rule->field) != UINT32_MAX) {
            return true;
        }
    }

    return false;
}


/*
 * The one initializer of the wrapper type whose only label is `spelling` (`init(wrappedValue:)`).
 * NONE: none, several, the type's initializers not all known, or memory ran out.
 * *declared: how many initializers the type declares; INITIALIZERS_NOT_COUNTED when not known.
 */
static uint32_t
labeled_initializer(Solver *solver, uint32_t wrapper, MsfSemaList spelling, uint32_t *declared) {
    Bind *bind = solver->bind;
    uint32_t label = spelling_name(bind, spelling, 0), init = initializer_name(bind);

    if (label == UINT32_MAX) {
        return NONE;
    }

    uint32_t wanted = compound_name(bind, bind->names, init, &label, 1);
    U32Buf targets = { 0 };
    uint32_t metatype = make_type(solver, TYPE_METATYPE, 0, &wrapper, 1), found = NONE, matches = 0;
    bool open, meta;
    uint32_t count = members_on(solver, metatype, init, NONE, &targets, &open, &meta);

    *declared = open ? INITIALIZERS_NOT_COUNTED : count;

    const uint32_t *target_items = u32_buf_cdata(&targets);
    for (uint32_t k = 0; k < count; k++) {
        if (target_labels_name(bind, target_items[k]) == wanted) {
            found = target_items[k];
            matches++;
        }
    }
    u32_buf_free(&targets);

    return matches == 1 && !open ? found : NONE;
}


/*
 * The record of the wrapped declaration `decl` in out->wrappers, made (all none) when it is not
 * there yet. NULL: memory ran out.
 */
static MsfSemaWrapper *wrapper_of(MsfSemaResult *out, uint32_t decl) {
    for (size_t i = 0; i < out->nwrappers; i++) {
        if (out->wrappers[i].decl == decl) {
            return &out->wrappers[i];
        }
    }

    MsfSemaWrapper made = { .decl = decl,
                            .storage = UINT32_MAX,
                            .projection = UINT32_MAX,
                            .wrapped_value = UINT32_MAX,
                            .projected_value = UINT32_MAX,
                            .init = UINT32_MAX };
    size_t had = out->nwrappers;

    PUSH(out, out->wrappers, out->nwrappers, out->wrappers_cap, made);
    return out->nwrappers == had ? NULL : &out->wrappers[had];
}


/*
 * The record's part of a `member` twin (`$v`): the twin as the projection when the wrapper has
 * the member, the member, and the member's type. A member not found (NONE) is kept as the
 * record's none: the two are the same value (UINT32_MAX).
 */
static void keep_projection(
    Solver *solver,
    MsfSemaWrapper *kept,
    const MsfSemaTwins *rule,
    uint32_t twin,
    uint32_t wrapper
) {
    uint32_t member = wrapper == NONE ? NONE : one_member(solver, wrapper, rule->member);
    uint32_t projected = member == NONE ? NONE : member_type(solver, wrapper, rule->member);

    kept->projection = member == NONE ? UINT32_MAX : twin;
    kept->projected_value = member;

    if (projected == NONE || !export_type(solver, projected, &kept->projected, 0)) {
        kept->projected = ty_none();
    }
}


/*
 * The record's part of the twin that is the wrapper itself (`_v`): the twin as the storage, the
 * wrapper's type, and, when the rule has a `value`, the member that holds it, the initializer a
 * written value makes the storage with (`= 3`: `init(wrappedValue:)`), and whether the storage is
 * made by the wrapper's memberwise initializer (none found, none declared). Targets not found
 * (NONE) are kept as the record's none, the same value.
 */
static void keep_storage(
    Solver *solver,
    MsfSemaWrapper *kept,
    const MsfSemaTwins *rule,
    uint32_t twin,
    uint32_t wrapper
) {
    Bind *bind = solver->bind;

    kept->storage = twin;

    if (wrapper == NONE || !export_type(solver, wrapper, &kept->wrapper, 0)) {
        kept->wrapper = ty_none();
    }

    if (wrapper != NONE && rule->value.n) {
        uint32_t declared = INITIALIZERS_NOT_COUNTED;

        kept->wrapped_value = one_member(solver, wrapper, rule->value);

        if (value_written(bind, kept->decl)) {
            kept->init = labeled_initializer(solver, wrapper, rule->value, &declared);
        }

        kept->memberwise = kept->init == UINT32_MAX && declared == 0;
    }
}


/*
 * MSF_SEMA_DECISIONS: each wrapped declaration of the file, its twins and what its wrapper does
 * with it (MsfSemaResult.wrappers), once all is solved. The wrappers are made as twin_type makes
 * them, inferring: what that binds comes after the expressions' types were kept (solve.c
 * keep_types). False when memory ran out.
 */
bool keep_wrappers(Solver *solver) {
    Bind *bind = solver->bind;
    MsfSemaResult *out = bind->out;

    if (!bind->decisions) {
        return true;
    }

    for (uint32_t d = 0; d < out->ndecls; d++) {
        const MsfDecl *twin = &out->decls[d];

        if (!twin->twin || !twin->twin_rule) {
            continue;
        }

        const MsfSemaTwins *rule = twins_rule_of(bind, twin);
        MsfSemaWrapper *kept = wrapper_of(out, twin->twin_of);

        if (!kept) {
            return false;
        }

        TypeParamMap plain = written_at(twin->node);
        uint32_t wrapper = twin_wrapper_type(solver, d, rule, &plain);
        type_param_map_free(&plain);

        if (rule->member.n) {
            keep_projection(solver, kept, rule, d, wrapper);
        } else {
            keep_storage(solver, kept, rule, d, wrapper);
        }
    }

    return !out->out_of_memory;
}
