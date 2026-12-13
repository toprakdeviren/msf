/* contract.c — msfdump -pr: what a result gives a compiler's back end through the API (sema.h),
 * written one record a line, for inspection and comparison with swiftc:
 *
 *   ref L:C NAME -> HANDLE, …   each reference's declarations (its one, once chosen)
 *   type NAME -> HANDLE         what declares each nominal type the result's types name
 *                               (`several N`, `unknown`, `builtin`; `alias HANDLE = TYPE`)
 *   expr L:C-L:C TYPE {NAME=HANDLE …}  each expression's type, what declares each type in it
 *                               (a type parameter by the scope of the node)
 *   decide L:C HOW -> HANDLE : TYPE   each choice the solution made (MSF_SEMA_DECIDED_*; a
 *                               requirement's witness: `[witness STATUS of HANDLE]`), then
 *     sub NAME = TYPE            the chosen's type parameters as the use puts them
 *     arg L:C LABEL -> K         where each argument goes
 *     param K LABEL FLAGS N : TYPE   each parameter: its flags, how many arguments go to it
 *   decl L:C NAME : TYPE          each declaration's type as solved
 *   conforms TYPE PROTOCOL        each conformance of the file's types, then
 *     witness REQUIREMENT -> HANDLE STATUS   each requirement's witness
 *     assoc NAME = TYPE           each associated type's
 *   capture L:C HANDLE [item FACTS]  what each closure (at L:C) captures
 *   write L:C HOW STEP …          each write's access path, root first
 *   literal L:C VALUE             each literal's value (a text's parts: `"…"`, `\(L:C)`)
 *   unknown L:C WHY NAME          what the names could not say (MSF_SEMA_UNKNOWN_*: open, unfound,
 *                               outside, guess, member, operator, limit)
 *   conv L:C HAVE -> WANT BY      each conversion applied (`line N SAYS`, `iuo`, `pointer`,
 *                               …; a member's base: `base of L:C`, the member's),
 *     part K HAVE -> WANT BY      `keypath`), then its parts under it
 *
 * A handle: `file L:C NAME` (a declaration of the file no module's table has), `top`/`member`
 * MODULE#INDEX and the declaration spelled with its type (msf_decl_spelled), `module NAME`,
 * `outside` (one of what is outside, not known which). */
#include "contract.h"

#include <stdlib.h>
#include <string.h>

static _Thread_local const MsfSemaTables *contract_rules;

/* The declaration a handle is, as a dump line writes it. */
static void print_handle(const MsfSemaResult *r, const MsfLexerToken *tokens, MsfDeclId id, FILE *out) {
  char text[512];
  switch (id.where) {
  case MSF_DECL_NONE:
    fputs("outside", out);
    return;
  case MSF_DECL_MODULE:
    fprintf(out, "module %s", msf_module_name(id.module) ? msf_module_name(id.module) : "?");
    return;
  case MSF_DECL_FILE: {
    const MsfLexerToken *t = &tokens[r->decls[id.index].token];
    msf_decl_spelled(contract_rules, r, id, MSF_SEMA_SPELL_TYPE, text, sizeof text);
    fprintf(out, "file %u:%u %s", t->line, t->col, text);
    return;
  }
  default: {
    const char *module = msf_module_name(id.module);
    msf_decl_spelled(contract_rules, r, id, MSF_SEMA_SPELL_TYPE, text, sizeof text);
    fprintf(out, "%s %s#%u %s", id.where == MSF_DECL_TOP ? "top" : "member", module ? module : "?",
            id.index, text);
  }
  }
}

static void print_refs(const MsfSemaResult *r, const MsfLexerToken *tokens, FILE *out) {
  for (size_t k = 0; k < r->nrefs; k++) {
    const MsfSemaRef *ref = &r->refs[k];
    const MsfLexerToken *t = &tokens[ref->token];
    uint32_t length;
    const uint8_t *name = ref->name == MSF_SEMA_NO_NAME ? NULL : msf_names_text(r->names, ref->name, &length);
    fprintf(out, "ref %u:%u %.*s ->", t->line, t->col, name ? (int)length : 0,
            name ? (const char *)name : "");
    if (ref->element)
      fprintf(out, " element %u", ref->element_index);
    for (uint32_t i = 0; i < ref->count; i++) {
      fputs(i ? ", " : " ", out);
      print_handle(r, tokens, msf_sema_target_decl(r, r->targets[ref->first + i]), out);
    }
    fprintf(out, "%s%s%s\n", ref->guess ? " [guess]" : "", ref->recovered ? " [recovered]" : "",
            ref->open ? " [open]" : "");
  }
}

static void print_types(const MsfSemaResult *r, const MsfLexerToken *tokens, FILE *out) {
  for (size_t k = 0; k < r->ntype_decls; k++) {
    const MsfSemaTypeDecl *t = &r->type_decls[k];
    uint32_t length;
    const uint8_t *name = msf_sema_name_shown(r->names, t->name, &length);
    fprintf(out, "type %.*s -> ", (int)length, (const char *)name);
    if (t->status == MSF_SEMA_TYPE_SEVERAL)
      fprintf(out, "several %u", t->count);
    else if (t->status == MSF_SEMA_TYPE_UNKNOWN)
      fputs("unknown", out);
    else if (t->status == MSF_SEMA_TYPE_BUILTIN)
      fputs("builtin", out);
    else if (t->status == MSF_SEMA_TYPE_ALIAS) {
      char text[512];
      fputs("alias ", out);
      print_handle(r, tokens, t->decl, out);
      if (t->aliased.kind != MSF_SEMA_TY_NONE &&
          msf_sema_ty_spelled(contract_rules, r->names, r->tyargs, r->module, t->aliased,
                              text, sizeof text))
        fprintf(out, " = %s", text);
    } else if (t->decl.where == MSF_DECL_NONE)
      fprintf(out, "%s type %u (no declaration)", t->module ? msf_module_name(t->module) : "file",
              t->type);
    else
      print_handle(r, tokens, t->decl, out);
    fputc('\n', out);
  }
}

/* A handle short: `Swift#164`, `file 3:10`. */
static void print_short(const MsfSemaResult *r, const MsfLexerToken *tokens, MsfDeclId id, FILE *out) {
  if (id.where == MSF_DECL_FILE) {
    const MsfLexerToken *t = &tokens[r->decls[id.index].token];
    fprintf(out, "file %u:%u", t->line, t->col);
  } else if (id.where == MSF_DECL_TOP || id.where == MSF_DECL_MEMBER) {
    const char *module = msf_module_name(id.module);
    fprintf(out, "%s%s#%u", id.where == MSF_DECL_MEMBER ? "member " : "", module ? module : "?",
            id.index);
  } else {
    fputs(id.where == MSF_DECL_MODULE ? "module" : "none", out);
  }
}

/* What declares each type in t (its arguments too), ` NAME=HANDLE`. */
static void print_type_decls(const MsfSemaResult *r, const MsfLexerToken *tokens, MsfSemaTy t, uint32_t scope,
                             int depth, FILE *out) {
  if (depth > 16 || t.kind == MSF_SEMA_TY_NONE)
    return;
  uint32_t length;
  const uint8_t *name = t.name == MSF_SEMA_NO_NAME ? NULL : msf_sema_name_shown(r->names, t.name, &length);
  if ((t.kind == MSF_SEMA_TY_GENERIC_PARAM || t.kind == MSF_SEMA_TY_DYNAMIC_SELF) && name) {
    fprintf(out, " %.*s=", (int)length, (const char *)name);
    print_short(r, tokens, msf_sema_param_decl(r, scope, t.name), out);
  } else if ((t.kind == MSF_SEMA_TY_NOMINAL || (t.kind == MSF_SEMA_TY_EXISTENTIAL && t.nargs == 0)) && name) {
    MsfSemaTypeDecl d = msf_sema_ty_decl(r, t);
    fprintf(out, " %.*s=", (int)length, (const char *)name);
    if (d.status == MSF_SEMA_TYPE_DECLARED)
      print_short(r, tokens, d.decl, out);
    else if (d.status == MSF_SEMA_TYPE_ALIAS) {
      fputs("alias ", out);
      print_short(r, tokens, d.decl, out);
    } else
      fputs(d.status == MSF_SEMA_TYPE_SEVERAL ? "several" : "unknown", out);
  }
  for (uint32_t i = 0; i < t.nargs; i++)
    print_type_decls(r, tokens, r->tyargs[t.args + i], scope, depth + 1, out);
}

static void print_exprs(const MsfSemaResult *r, const MsfLexerToken *tokens, const MsfParserResult *tree, FILE *out) {
  for (size_t id = 0; r->expr_tys && id < r->nexpr_tys; id++) {
    MsfSemaTy t = r->expr_tys[id];
    if (t.kind == MSF_SEMA_TY_NONE)
      continue;
    const MsfParserNode *n = &tree->nodes[id];
    uint32_t from = r->expr_from && r->expr_from[id] ? r->expr_from[id] - 1 : n->first;
    const MsfLexerToken *a = &tokens[from], *z = &tokens[n->end > n->first ? n->end - 1 : n->first];
    char text[512];
    msf_sema_ty_spelled(contract_rules, r->names, r->tyargs, r->module, t, text, sizeof text);
    fprintf(out, "expr %u:%u-%u:%u %s {", a->line, a->col, z->line, z->col, text);
    print_type_decls(r, tokens, t, msf_sema_node_scope(r, (uint32_t)id), 0, out);
    fputs(" }\n", out);
  }
}

static const char *const how_names[] = {"one", "tie", "recovery", "ambiguous", "none",
                                        "undecided"};

/* A type of the result as a message writes it, `?` not known. */
static void print_ty(const MsfSemaResult *r, MsfSemaTy t, bool known, FILE *out) {
  char text[512];
  if (!known || !msf_sema_ty_spelled(contract_rules, r->names, r->tyargs, r->module, t, text,
                               sizeof text))
    fputs("?", out);
  else
    fputs(text, out);
}

static void print_label(const MsfSemaResult *r, uint32_t label, FILE *out) {
  uint32_t length;
  if (label == MSF_SEMA_ANY_LABEL) { /* a pattern's, that takes any (`case .u(let r)`) */
    fputs("*", out);
    return;
  }
  const uint8_t *text = label == MSF_SEMA_NO_NAME ? NULL : msf_names_text(r->names, label, &length);
  fprintf(out, "%.*s", text ? (int)length : 1, text ? (const char *)text : "_");
}

static const char *const witness_status[] = {"found", "several", "synthesized", "operator",
                                             "none", "open", "unchecked"};

static void print_decisions(const MsfSemaResult *r, const MsfLexerToken *tokens, const MsfParserResult *tree,
                            FILE *out) {
  static const char *const flags[] = {"default", "variadic", "inout", "function", "escaping",
                                      "self_unknown", "byname", "collected"};
  for (size_t k = 0; k < r->ndecisions; k++) {
    const MsfSemaDecision *d = &r->decisions[k];
    const MsfLexerToken *t = d->token == UINT32_MAX ? NULL : &tokens[d->token];
    fprintf(out, "decide %u:%u %s%s%s%s%s%s", t ? t->line : 0, t ? t->col : 0,
            how_names[d->how], d->several ? " several" : "",
            d->on_guess ? " on_guess" : "", d->unsure ? " unsure" : "",
            d->initializer ? " initializer" : "", d->cut ? " cut" : "");
    if (d->chosen.where != MSF_DECL_NONE) {
      fputs(" -> ", out);
      print_handle(r, tokens, d->chosen, out);
    } else if (d->target_kind == MSF_SEMA_TARGET_OUTSIDE) {
      fputs(" -> outside", out);
    }
    fputs(" : ", out);
    print_ty(r, d->type, d->type.kind != MSF_SEMA_TY_NONE, out);
    if (d->requirement.where != MSF_DECL_NONE) {
      fprintf(out, " [witness %s of ", witness_status[d->witness]);
      print_handle(r, tokens, d->requirement, out);
      fputc(']', out);
    }
    fputc('\n', out);
    for (uint32_t i = 0; i < d->nsubs; i++) {
      const MsfSemaSubstitution *sub = &r->substitutions[d->subs + i];
      fputs("  sub ", out);
      print_label(r, sub->name, out);
      fputs(" = ", out);
      print_ty(r, sub->type, sub->known, out);
      fputs(sub->own ? " (own)\n" : " (owner)\n", out);
    }
    for (uint32_t i = 0; i < d->nargs; i++) {
      const MsfSemaArgument *a = &r->arguments[d->args + i];
      const MsfLexerToken *v = a->node == UINT32_MAX ? NULL : &tokens[tree->nodes[a->node].first];
      fprintf(out, "  arg %u:%u ", v ? v->line : 0, v ? v->col : 0);
      print_label(r, a->label, out);
      if (a->param == UINT32_MAX)
        fputs(" -> none", out);
      else
        fprintf(out, " -> %u", a->param);
      fputs(a->trailing ? " trailing\n" : "\n", out);
    }
    for (uint32_t i = 0; i < d->nparams; i++) {
      const MsfSemaCallParam *p = &r->call_params[d->params + i];
      fprintf(out, "  param %u ", i);
      print_label(r, p->label, out);
      for (unsigned f = 0; f < 8; f++)
        if (p->flags >> f & 1)
          fprintf(out, " %s", flags[f]);
      fprintf(out, " %u : ", p->nargs);
      print_ty(r, p->type, p->known, out);
      fputc('\n', out);
    }
  }
}

static void print_decl_types(const MsfSemaResult *r, const MsfLexerToken *tokens, FILE *out) {
  for (size_t d = 0; r->decl_tys && d < r->ndecls; d++) {
    const MsfDecl *decl = &r->decls[d];
    if (decl->implicit && !decl->twin)
      continue;
    const MsfLexerToken *t = &tokens[decl->token];
    uint32_t length;
    const uint8_t *name = msf_names_text(r->names, decl->name, &length);
    fprintf(out, "decl %u:%u %.*s : ", t->line, t->col, (int)length, (const char *)name);
    print_ty(r, r->decl_tys[d], r->decl_tys[d].kind != MSF_SEMA_TY_NONE, out);
    fputc('\n', out);
  }
}

static void print_conformances(const MsfSemaResult *r, const MsfLexerToken *tokens, FILE *out) {
  const char *const *status = witness_status;
  for (size_t k = 0; k < r->nconformances; k++) {
    const MsfSemaConformance *c = &r->conformances[k];
    uint32_t tl, pl;
    const uint8_t *type = msf_sema_name_shown(r->names, r->types[c->type].name, &tl);
    const uint8_t *protocol = msf_sema_name_shown(r->names, c->protocol, &pl);
    fprintf(out, "conforms %s%.*s %.*s ->", r->types[c->type].extends ? "extension " : "", (int)tl,
            (const char *)type, (int)pl, (const char *)protocol);
    if (c->protocol_decl.where != MSF_DECL_NONE) {
      fputc(' ', out);
      print_short(r, tokens, c->protocol_decl, out);
    }
    fprintf(out, "%s%s\n", c->refined ? " refined" : "", c->open ? " open" : "");
    for (uint32_t i = 0; i < c->nwitnesses; i++) {
      const MsfSemaWitness *w = &r->witnesses[c->witnesses + i];
      char text[512];
      msf_decl_spelled(contract_rules, r, w->requirement, 0, text, sizeof text);
      fprintf(out, "  witness %s -> ", text);
      if (w->witness.where != MSF_DECL_NONE)
        print_handle(r, tokens, w->witness, out);
      else
        fputs("-", out);
      fprintf(out, " %s%s\n", w->status < 7 ? status[w->status] : "?",
              w->from_protocol_extension ? " default" : "");
    }
    for (uint32_t i = 0; i < c->nbindings; i++) {
      const MsfSemaAssocBinding *a = &r->assoc_bindings[c->bindings + i];
      fputs("  assoc ", out);
      print_label(r, a->name, out);
      fputs(" = ", out);
      print_ty(r, a->type, a->known, out);
      fputc('\n', out);
    }
  }
}

static void print_captures(const MsfSemaResult *r, const MsfLexerToken *tokens, const MsfParserResult *tree,
                           FILE *out) {
  for (size_t k = 0; k < r->ncaptures; k++) {
    const MsfSemaCapture *c = &r->captures[k];
    const MsfLexerToken *t = &tokens[tree->nodes[c->closure].first];
    fprintf(out, "capture %u:%u ", t->line, t->col);
    print_handle(r, tokens, c->decl, out);
    if (c->item != UINT32_MAX) {
      fputs(" [item", out);
      for (uint32_t f = 0; f < contract_rules->nfacts; f++)
        if (msf_sema_facts_has(c->facts, (int)f))
          fprintf(out, " %.*s", (int)contract_rules->facts[f].nname,
                  contract_rules->text + contract_rules->facts[f].name);
      fputs("]", out);
    }
    fputc('\n', out);
  }
}

static void print_accesses(const MsfSemaResult *r, const MsfLexerToken *tokens, FILE *out) {
  static const char *const hows[] = {"assign", "inout", "mutating", "through", "expected",
                                     "enclosing", "argument", "operand"};
  static const char *const kinds[] = {"root", "self", "member", "subscript", "element", "unknown"};
  for (size_t k = 0; k < r->naccesses; k++) {
    const MsfSemaAccess *a = &r->accesses[k];
    const MsfLexerToken *t = &tokens[a->at];
    fprintf(out, "write %u:%u %s", t->line, t->col, a->how < 8 ? hows[a->how] : "?");
    for (uint32_t i = 0; i < a->nsteps; i++) {
      const MsfSemaAccessStep *step = &r->access_steps[a->steps + i];
      fprintf(out, "%s %s ", i ? " ." : " :", step->kind < 6 ? kinds[step->kind] : "?");
      if (step->decl.where != MSF_DECL_NONE)
        print_short(r, tokens, step->decl, out);
      else
        fputs("-", out);
    }
    fputc('\n', out);
  }
}

static const char *const unknown_words[MSF_SEMA_NUNKNOWNS] = {"open", "unfound", "outside", "guess",
                                                               "member", "operator", "limit"};

/* What the names could not say (MsfSemaResult.unknowns), in token order as noted. */
static void print_unknowns(const MsfSemaResult *r, const MsfLexerToken *tokens, uint32_t ntokens, FILE *out) {
  for (size_t k = 0; k < r->nunknowns; k++) {
    const MsfSemaUnknown *u = &r->unknowns[k];
    if (u->token == MSF_SEMA_NO_TOKEN || u->token >= ntokens) {
      fprintf(out, "unknown ?:? %s", u->why < MSF_SEMA_NUNKNOWNS ? unknown_words[u->why] : "?");
    } else {
      const MsfLexerToken *t = &tokens[u->token];
      fprintf(out, "unknown %u:%u %s", t->line, t->col, u->why < MSF_SEMA_NUNKNOWNS ? unknown_words[u->why] : "?");
    }
    if (u->name != MSF_SEMA_NO_NAME) {
      uint32_t length;
      const uint8_t *name = msf_sema_name_shown(r->names, u->name, &length);
      if (name)
        fprintf(out, " %.*s", (int)length, (const char *)name);
    }
    fputc('\n', out);
  }
}

static void print_literals(const MsfSemaResult *r, const MsfLexerToken *tokens, const MsfParserResult *tree,
                           FILE *out) {
  for (size_t k = 0; k < r->nliterals; k++) {
    const MsfSemaLiteralValue *v = &r->literals[k];
    const MsfLexerToken *t = &tokens[tree->nodes[v->node].first];
    fprintf(out, "literal %u:%u", t->line, t->col);
    if (v->kind == MSF_SEMA_LITERAL_NUMBER && v->integer)
      fprintf(out, " %s%llu", v->negative ? "-" : "", (unsigned long long)v->magnitude);
    else if (v->kind == MSF_SEMA_LITERAL_NUMBER)
      fprintf(out, " %.17g", v->value);
    for (uint32_t i = 0; v->kind == MSF_SEMA_LITERAL_TEXT && i < v->nparts; i++) {
      const MsfSemaStringPart *p = &r->string_parts[v->parts + i];
      if (p->interpolation) {
        const MsfLexerToken *at = &tokens[tree->nodes[p->node].first];
        fprintf(out, " \\(%u:%u)", at->line, at->col);
        continue;
      }
      fputs(" \"", out);
      for (uint32_t c = 0; c < p->length; c++) {
        char ch = r->literal_text[p->text + c];
        if (ch == '\n')
          fputs("\\n", out);
        else if (ch == '"' || ch == '\\')
          fprintf(out, "\\%c", ch);
        else
          fputc(ch, out);
      }
      fputc('"', out);
    }
    fprintf(out, "%s%s%s\n", v->overflow ? " [overflow]" : "", v->multiline ? " [multiline]" : "",
            v->known ? "" : " [not known]");
  }
}

static const char *const says_names[] = {"yes", "no", "unknown", "unwrap", "reaches", "parts",
                                         "elements", "adopts", "erases", "reorder"};

/* The word a nominal type's declaration is declared with (`[class]`, `[protocol]`): its
   module's table's, or the file's own. */
static void print_declared_kind(const MsfSemaResult *r, MsfSemaTy t, FILE *out) {
  MsfSemaTypeDecl d = msf_sema_ty_decl(r, t);
  if (d.status != MSF_SEMA_TYPE_DECLARED || msf_sema_ty_is_optional(t) || msf_sema_ty_is_metatype(t))
    return;
  uint32_t kind = MSF_SEMA_NO_NAME, length;
  const MsfNames *names = r->names;
  MsfSemaTypeInfo info;
  if (d.module && msf_module_type(d.module, d.type, &info))
    kind = info.kind, names = msf_module_names(d.module);
  else if (!d.module && d.type < r->ntypes)
    kind = r->types[d.type].kind;
  const uint8_t *text = kind == MSF_SEMA_NO_NAME ? NULL : msf_names_text(names, kind, &length);
  if (text)
    fprintf(out, " [%.*s]", (int)length, (const char *)text);
}

static void print_conversions(const MsfSemaResult *r, const MsfLexerToken *tokens, const MsfParserResult *tree,
                              FILE *out) {
  for (size_t k = 0; k < r->nconversions; k++) {
    const MsfSemaConversion *c = &r->conversions[k];
    uint32_t depth = 0;
    for (uint32_t p = c->parent; p && depth < 32; p = r->conversions[p - 1].parent)
      depth++;
    for (uint32_t d = 0; d < depth; d++)
      fputs("  ", out);
    if (c->parent)
      c->part == UINT32_MAX ? fputs("part wrapped ", out) : fprintf(out, "part %u ", c->part);
    else {
      const MsfLexerToken *t = c->first == UINT32_MAX ? NULL : &tokens[c->first];
      fprintf(out, "conv %u:%u ", t ? t->line : 0, t ? t->col : 0);
    }
    print_ty(r, c->have, c->have.kind != MSF_SEMA_TY_NONE, out);
    fputs(" -> ", out);
    print_ty(r, c->want, c->want.kind != MSF_SEMA_TY_NONE, out);
    if (c->nsources) {
      fputs(" [sources", out);
      for (uint32_t i = 0; i < c->nsources; i++)
        fprintf(out, " %u", r->conversion_sources[c->sources + i]);
      fputc(']', out);
    }
    if (c->by == MSF_SEMA_CONVERTED_BY_LINE && c->line < contract_rules->nwhens) {
      const MsfSemaWhen *w = &contract_rules->whens[c->line]; /* `…/02-types.scope:281: when …` */
      const char *where = contract_rules->text + w->where, *colon = memchr(where, ':', w->nwhere);
      const char *end = colon ? memchr(colon + 1, ':', w->nwhere - (size_t)(colon + 1 - where)) : NULL;
      const char *slash = where;
      for (const char *x = where; end && x < end; x++)
        if (*x == '/')
          slash = x + 1;
      fprintf(out, " %.*s %s", end ? (int)(end - slash) : 0, slash,
              c->says < sizeof says_names / sizeof says_names[0] ? says_names[c->says] : "?");
    } else if (c->by == MSF_SEMA_CONVERTED_BY_LINE)
      fprintf(out, " line %u %s", c->line, c->says < sizeof says_names / sizeof says_names[0] ? says_names[c->says] : "?");
    else
      fputs(c->by == MSF_SEMA_CONVERTED_BY_IUO       ? " iuo"
            : c->by == MSF_SEMA_CONVERTED_BY_POINTER ? " pointer"
                                               : " keypath", out);
    fprintf(out, "%s%s", c->converts == 1 ? "" : c->converts == 0 ? " [fails]" : " [unknown]",
            c->known ? "" : " [not known through]");
    print_declared_kind(r, c->want, out);
    if (c->have.kind == MSF_SEMA_TY_GENERIC_PARAM || c->have.kind == MSF_SEMA_TY_DYNAMIC_SELF ||
        c->have.kind == MSF_SEMA_TY_DEPENDENT_MEMBER)
      fputs(" [have parameter]", out);
    if (c->base) { /* the member's base: at the member's token */
      const MsfLexerToken *m = &tokens[tree->nodes[c->node].first];
      fprintf(out, " base of %u:%u", m->line, m->col);
    }
    fputc('\n', out);
  }
}

/* LX_RECORD_BYTES=1: what the records hold, to stderr (`records PATH BYTES` and each kind's). */
static void print_record_bytes(const MsfSemaResult *r, const char *path) {
  size_t parts[] = {
      r->ndecisions * sizeof *r->decisions + r->nsubstitutions * sizeof *r->substitutions +
          r->narguments * sizeof *r->arguments + r->ncall_params * sizeof *r->call_params,
      r->nconversions * sizeof *r->conversions,
      r->nconformances * sizeof *r->conformances + r->nwitnesses * sizeof *r->witnesses +
          r->nassoc_bindings * sizeof *r->assoc_bindings,
      r->ncaptures * sizeof *r->captures,
      r->naccesses * sizeof *r->accesses + r->naccess_steps * sizeof *r->access_steps,
      r->nliterals * sizeof *r->literals + r->nstring_parts * sizeof *r->string_parts +
          r->nliteral_text,
      (r->node_scopes ? r->tree_nodes * sizeof *r->node_scopes : 0) +
          (r->decl_tys ? r->ndecls * sizeof *r->decl_tys : 0) +
          r->nparam_decls * sizeof *r->param_decls + r->ntype_decls * sizeof *r->type_decls +
          r->nplaces * sizeof *r->place_decls};
  size_t all = 0;
  for (size_t i = 0; i < sizeof parts / sizeof *parts; i++)
    all += parts[i];
  fprintf(stderr, "records %s %zu decisions %zu conversions %zu conformances %zu captures %zu "
                  "accesses %zu literals %zu types+scopes %zu\n",
          path, all, parts[0], parts[1], parts[2], parts[3], parts[4], parts[5], parts[6]);
}

void print_contract(const MsfSemaTables *rules, const MsfSemaResult *r, const MsfLexerToken *tokens,
                    const MsfParserResult *tree, const char *path, FILE *out) {
  contract_rules = rules;
  if (getenv("LX_RECORD_BYTES"))
    print_record_bytes(r, path);
  if (r->own_unmatched)
    fprintf(out, "%s: own declarations not matched in its module's table\n", path);
  print_refs(r, tokens, out);
  print_types(r, tokens, out);
  print_exprs(r, tokens, tree, out);
  print_decl_types(r, tokens, out);
  print_conformances(r, tokens, out);
  print_decisions(r, tokens, tree, out);
  print_captures(r, tokens, tree, out);
  print_accesses(r, tokens, out);
  print_literals(r, tokens, tree, out);
  print_unknowns(r, tokens, tree ? tree->ntokens : 0, out);
  print_conversions(r, tokens, tree, out);
  contract_rules = NULL;
}
