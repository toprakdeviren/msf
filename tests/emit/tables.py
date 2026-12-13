"""tables.py AST COUNTS OUT: the comparator and the filler of lxc's three table sets, read from
their headers.

`make check-emit` (run.sh) passes clang's JSON AST of headers.c (lexer_tables.h, parser_tables.h,
sema_tables.h), counts.txt and a folder. The fields are the AST's, none listed by hand, so a field
added to a header is compared and filled too. This writes, for MsfLexerTables, MsfParserTables,
MsfSemaTables and every record they reach (check.h):

OUT/compare.c, compare_RECORD(comparison, path, memory, generated):
  a number, a bool                 its value
  a string (const char *)          its text; either may be NULL
  a record                         its fields (an anonymous one in place)
  an array inside the record       numbers: its bytes; records: item by item
  a pointer                        as many items as counts.txt or its sibling n<FIELD> says:
                                   numbers by their bytes, strings by their text, records item
                                   by item; a pool of text (counts.txt `text`) by its bytes

OUT/fill.c, fill_RECORD(fill, record), the poke's tables: every field a value of its own, so a
field a writer forgets, or two it swaps, shows. In this order:
  1. each number its own value (fill_number), a bool 1, a string `p<k>`, records and arrays
     inside the record the same;
  2. the counts of its pointers (a field their counts read) 2, 3, 4 …, a different one each;
  3. the record's hook (counts.txt `hook`): poke_RECORD, a value the writer relies on;
  4. each pointer the hook left NULL: as many items as its count, each filled the same way.

A pointer field with no count, a type it does not know, or a line of counts.txt that names
nothing ends the generator with status 1: a field is never skipped silently.

  THE AST        records and typedefs by name; a field's type resolved to what it is
  THE MODEL      each reachable record's fields, classified
  THE COMPARATOR compare.c
  THE FILLER     fill.c
"""

import json
import re
import sys


ROOTS = ["MsfLexerTables", "MsfParserTables", "MsfSemaTables"]

# The integer types a field may resolve to, and whether each is signed.
INTEGERS = {
    "char": True, "signed char": True, "unsigned char": False,
    "short": True, "unsigned short": False, "int": True, "unsigned int": False,
    "long": True, "unsigned long": False, "long long": True, "unsigned long long": False,
}


class GeneratorError(Exception):
    pass


# ============================================================
# THE AST
# ============================================================

class Ast:
    """The records (complete definitions) and typedefs of the translation unit, by name."""

    def __init__(self, unit):
        self.records_by_id = {}
        self.records = {}
        self.typedefs = {}

        for node in unit.get("inner", []):
            if node.get("kind") == "RecordDecl" and node.get("completeDefinition"):
                self.records_by_id[node["id"]] = node
                if node.get("name"):
                    self.records.setdefault(node["name"], node)

        for node in unit.get("inner", []):
            if node.get("kind") != "TypedefDecl":
                continue
            self.typedefs[node["name"]] = node["type"]["qualType"]
            record = self.typedef_record(node)
            if record is not None:
                self.records[node["name"]] = record

    def typedef_record(self, typedef):
        """The complete record a typedef names, or None."""
        for inner in typedef.get("inner", []):
            tag = inner.get("ownedTagDecl") or {}
            if tag.get("id") in self.records_by_id:
                return self.records_by_id[tag["id"]]
            for deeper in inner.get("inner", []):
                decl = deeper.get("decl") or {}
                if decl.get("id") in self.records_by_id:
                    return self.records_by_id[decl["id"]]
        return None

    def resolve(self, type_text):
        """What a type spelled TYPE_TEXT is: ("bool",), ("number", signed), ("record", name), or
        None when it is none of them."""
        text = re.sub(r"\s+", " ", strip_const(type_text))
        seen = set()
        while True:
            if text in ("_Bool", "bool"):
                return ("bool",)
            if text in INTEGERS:
                return ("number", INTEGERS[text])
            if text.startswith("enum "):
                return ("number", True)
            if text.startswith("struct "):
                text = text[len("struct "):]
            if text in self.records:
                return ("record", text)
            if text in self.typedefs and text not in seen:
                seen.add(text)
                text = strip_const(self.typedefs[text])
                continue
            return None


def strip_const(text):
    return re.sub(r"\b(const|volatile)\b", "", text).strip()


def pointer_target(type_text):
    """The type a pointer type points to, or None when it is no pointer."""
    text = type_text.strip()
    if text.endswith("const"):
        text = text[: -len("const")].strip()
    if not text.endswith("*"):
        return None
    return text[:-1].strip()


def is_char(type_text):
    return strip_const(type_text) == "char"


# ============================================================
# THE MODEL
# ============================================================

class Field:
    """A field of a record, classified. kind: "number" (signed), "bool", "string", "record"
    (record), "anonymous" (fields), "array" (element, dims), "pointer" (element, item_type,
    count), "text" (count). An element is ("number", signed), ("bool",), ("string",) or
    ("record", name). skip: why it is not compared, or None."""

    def __init__(self, name, kind, **facts):
        self.name = name
        self.kind = kind
        self.skip = None
        self.__dict__.update(facts)


class Counts:
    """counts.txt: RECORD.FIELD COUNT | text COUNT | skip REASON, and RECORD hook; each line must
    name something."""

    def __init__(self, path):
        self.entries = {}
        self.hooks = set()
        self.used = set()
        with open(path, encoding="utf-8") as lines:
            for number, line in enumerate(lines, 1):
                self.read_line(path, number, line.strip())

    def read_line(self, path, number, line):
        if not line or line.startswith("#"):
            return
        parts = line.split(None, 1)
        if len(parts) == 2 and "." not in parts[0] and parts[1] == "hook":
            self.hooks.add(parts[0])
            return
        if len(parts) < 2 or "." not in parts[0]:
            raise GeneratorError(f"{path}:{number}: RECORD.FIELD and what it is, or RECORD hook")
        words = parts[1].split(None, 1)
        if words[0] in ("text", "skip"):
            if len(words) < 2:
                raise GeneratorError(f"{path}:{number}: {words[0]} needs what follows it")
            self.entries[parts[0]] = (words[0], words[1])
        else:
            self.entries[parts[0]] = ("count", parts[1])

    def get(self, key):
        entry = self.entries.get(key)
        if entry is not None:
            self.used.add(key)
        return entry

    def check_all_used(self, records):
        unused = sorted(set(self.entries) - self.used)
        if unused:
            raise GeneratorError(f"counts.txt: {', '.join(unused)}: no such field")
        unknown = sorted(self.hooks - set(records))
        if unknown:
            raise GeneratorError(f"counts.txt: {', '.join(unknown)}: no such record to hook")


class Model:
    """Each record reachable from the roots, its fields classified, in a stable order."""

    def __init__(self, ast, counts):
        self.ast = ast
        self.counts = counts
        self.records = {}
        pending = list(ROOTS)
        while pending:
            name = pending.pop(0)
            if name in self.records:
                continue
            if name not in ast.records:
                raise GeneratorError(f"{name}: no such record in the headers")
            fields = self.fields_of(name, ast.records[name])
            self.records[name] = fields
            pending.extend(self.records_named(fields))
        counts.check_all_used(self.records)

    def records_named(self, fields):
        for field in fields:
            element = getattr(field, "element", None)
            if field.kind == "record":
                yield field.record
            elif field.kind == "anonymous":
                yield from self.records_named(field.fields)
            elif element and element[0] == "record":
                yield element[1]

    def fields_of(self, record_name, record):
        """The record's fields; an anonymous struct's own fields where it is a member."""
        fields = []
        anonymous = None
        members = record.get("inner", [])
        names = {member.get("name") for member in members if member.get("kind") == "FieldDecl"}
        for member in members:
            if member.get("kind") == "RecordDecl":
                anonymous = member
                continue
            if member.get("kind") != "FieldDecl":
                continue
            if member.get("isBitfield"):
                raise GeneratorError(f"{record_name}.{member['name']}: a bit-field")
            key = f"{record_name}.{member['name']}"
            entry = self.counts.get(key)
            if entry and entry[0] == "skip" and "(*)" in member["type"].get("desugaredQualType", member["type"]["qualType"]):
                field = Field(member["name"], "opaque")
                field.skip = entry[1]
                fields.append(field)
                continue
            field = self.classify(key, member, anonymous, names,
                                  entry if entry and entry[0] != "skip" else None)
            if entry and entry[0] == "skip":
                field.skip = entry[1]
            fields.append(field)
        return fields

    def classify(self, key, member, anonymous, sibling_names, entry):
        name = member["name"]
        type_text = member["type"]["qualType"]

        if "(unnamed" in type_text or "(anonymous" in type_text:
            if anonymous is None:
                raise GeneratorError(f"{key}: an anonymous record not found before it")
            inner = self.fields_of(key, anonymous)
            if any(field.kind in ("pointer", "text") for field in inner):
                raise GeneratorError(f"{key}: an anonymous record with a pointer; name its type")
            return Field(name, "anonymous", fields=inner)

        array = re.fullmatch(r"(.*?)\s*((?:\[\d+\])+)", type_text)
        if array:
            element = self.element_of(key, array.group(1))
            dims = [int(size) for size in re.findall(r"\[(\d+)\]", array.group(2))]
            if element[0] in ("string", "record") and len(dims) > 1:
                raise GeneratorError(f"{key}: an array of {element[0]}s of {len(dims)} dimensions")
            return Field(name, "array", element=element, dims=dims)

        target = pointer_target(type_text)
        if target is not None:
            return self.classify_pointer(key, name, target, entry, sibling_names)

        if entry:
            raise GeneratorError(f"counts.txt: {key} is no pointer field")
        resolved = self.ast.resolve(type_text)
        if resolved is None:
            raise GeneratorError(f"{key}: type '{type_text}' is not known to tables.py")
        if resolved[0] == "record":
            return Field(name, "record", record=resolved[1])
        if resolved[0] == "bool":
            return Field(name, "bool")
        return Field(name, "number", signed=resolved[1])

    def classify_pointer(self, key, name, target, entry, sibling_names):
        if is_char(target):
            if entry and entry[0] == "text":
                return Field(name, "text", count=entry[1])
            if entry:
                raise GeneratorError(f"counts.txt: {key} is a string; only `text` or `skip`")
            return Field(name, "string")
        if entry and entry[0] == "text":
            raise GeneratorError(f"counts.txt: {key}: `text` is for a char pointer")
        if entry:
            count = entry[1]
        elif "n" + name in sibling_names:
            count = "r->n" + name
        else:
            raise GeneratorError(f"{key}: no count; add it to tests/emit/counts.txt")
        element = self.element_of(key, target)
        item_type = "const char *" if element[0] == "string" else strip_const(target)
        return Field(name, "pointer", element=element, item_type=item_type, count=count)

    def element_of(self, key, type_text):
        inner = pointer_target(type_text)
        if inner is not None:
            if is_char(inner):
                return ("string",)
            raise GeneratorError(f"{key}: a pointer to '{type_text}'")
        resolved = self.ast.resolve(type_text)
        if resolved is None:
            raise GeneratorError(f"{key}: type '{type_text}' is not known to tables.py")
        return resolved


# ============================================================
# WRITING C
# ============================================================

class Writer:
    """Lines of C, indented by the blocks open."""

    def __init__(self):
        self.lines = []
        self.depth = 0

    def line(self, text=""):
        self.lines.append(("    " * self.depth + text) if text else "")

    def open(self, text):
        self.line(text + " {" if text else "{")
        self.depth += 1

    def close(self, text="}"):
        self.depth -= 1
        self.line(text)

    def save(self, path):
        with open(path, "w", encoding="utf-8") as file:
            file.write("\n".join(self.lines) + "\n")


def count_expression(count, record):
    """A count of counts.txt (over `r`) over another record's name."""
    return re.sub(r"\br->", record + "->", count)


def innermost(access, dims):
    """`memory->A[0][0]`: an array's innermost item, for its size."""
    return access + "[0]" * len(dims)


def is_signed(element):
    return element[0] == "number" and element[1]


# ============================================================
# THE COMPARATOR
# ============================================================

def compare_fields(out, fields, access, path, level):
    """The comparisons of FIELDS, read as memory->ACCESS<name> and generated->ACCESS<name>, at
    PATH (a Path pointer); LEVEL numbers the nested paths' names."""
    for field in fields:
        compare_field(out, field, access, path, level)


def compare_number(out, element, path, field_name, memory, generated):
    function = "same_signed" if is_signed(element) else "same_unsigned"
    out.line(f"{function}(comparison, {path}, {field_name}, {memory}, {generated});")


def compare_field(out, field, access, path, level):
    memory = f"memory->{access}{field.name}"
    generated = f"generated->{access}{field.name}"
    quoted = f'"{field.name}"'
    at = f"at{level}"

    if field.skip:
        out.line(f"/* {field.name}: not compared ({field.skip}) */")
    elif field.kind == "number":
        compare_number(out, ("number", field.signed), path, quoted, memory, generated)
    elif field.kind == "bool":
        compare_number(out, ("bool",), path, quoted, memory, generated)
    elif field.kind == "string":
        out.line(f"same_string(comparison, {path}, {quoted}, {memory}, {generated});")
    elif field.kind == "record":
        out.open("")
        out.line(f"Path {at} = {{ {path}, {quoted}, -1 }};")
        out.line(f"compare_{field.record}(comparison, &{at}, &{memory}, &{generated});")
        out.close()
    elif field.kind == "anonymous":
        out.open("")
        out.line(f"Path {at} = {{ {path}, {quoted}, -1 }};")
        compare_fields(out, field.fields, f"{access}{field.name}.", f"&{at}", level + 1)
        out.close()
    elif field.kind == "array":
        compare_array(out, field, memory, generated, path, at)
    elif field.kind == "text":
        compare_count(out, field, path)
        out.line(f"same_items(comparison, {path}, {quoted}, {memory}, {generated}, memory_count, 1);")
        out.close()
        out.close()
    elif field.kind == "pointer":
        compare_pointer(out, field, memory, generated, path, at)


def compare_array(out, field, memory, generated, path, at):
    quoted = f'"{field.name}"'
    if field.element[0] == "record":
        out.open(f"for (size_t index = 0; index < sizeof {memory} / sizeof {memory}[0]; index++)")
        out.line(f"Path {at} = {{ {path}, {quoted}, (long)index }};")
        out.line(f"compare_{field.element[1]}(comparison, &{at}, &{memory}[index], &{generated}[index]);")
        out.close()
    else:
        item = innermost(memory, field.dims)
        out.line(f"same_items(comparison, {path}, {quoted}, {memory}, {generated}, "
                 f"sizeof {memory} / sizeof {item}, sizeof {item});")


def compare_count(out, field, path):
    """Opens two blocks: the counts, then the items when both sides have them."""
    out.open("")
    out.line(f"size_t memory_count = (size_t)({count_expression(field.count, 'memory')});")
    out.line(f"size_t generated_count = (size_t)({count_expression(field.count, 'generated')});")
    out.line("")
    out.open(f'if (same_count(comparison, {path}, "{field.name}", memory_count, generated_count, '
             f"memory->{field.name}, generated->{field.name}))")


def compare_pointer(out, field, memory, generated, path, at):
    quoted = f'"{field.name}"'
    compare_count(out, field, path)
    element = field.element
    if element[0] in ("number", "bool"):
        out.line(f"same_items(comparison, {path}, {quoted}, {memory}, {generated}, memory_count, "
                 f"sizeof *{memory});")
    else:
        out.open("for (size_t index = 0; index < memory_count; index++)")
        out.line(f"Path {at} = {{ {path}, {quoted}, (long)index }};")
        if element[0] == "string":
            out.line(f"same_string(comparison, &{at}, NULL, {memory}[index], {generated}[index]);")
        else:
            out.line(f"compare_{element[1]}(comparison, &{at}, &{memory}[index], &{generated}[index]);")
        out.close()
    out.close()
    out.close()


def write_comparator(model, path):
    out = Writer()
    out.line("/* compare.c: GENERATED by tests/emit/tables.py from the table headers; do not edit. */")
    out.line('#include "check.h"')
    out.line("")
    for name in model.records:
        if name not in ROOTS:
            out.line(f"static void compare_{name}(Comparison *comparison, const Path *path, "
                     f"const {name} *memory, const {name} *generated);")
    for name, fields in model.records.items():
        out.line("")
        storage = "" if name in ROOTS else "static "
        out.open(f"{storage}void compare_{name}(Comparison *comparison, const Path *path, "
                 f"const {name} *memory, const {name} *generated)")
        compare_fields(out, fields, "", "path", 1)
        out.close()
    out.save(path)


# ============================================================
# THE FILLER
# ============================================================

def fill_element(out, element, target):
    """TARGET (an lvalue) given the next value of its kind."""
    if element[0] == "bool":
        out.line(f"{target} = 1;")
    elif element[0] == "number":
        out.line(f"{target} = fill_number(fill, sizeof {target}, {'true' if element[1] else 'false'});")
    elif element[0] == "string":
        out.line(f"{target} = fill_string(fill);")
    else:
        out.line(f"fill_{element[1]}(fill, &{target});")


def fill_values(out, fields, access):
    """Step 1: every field but the pointers, read as record->ACCESS<name>."""
    for field in fields:
        target = f"record->{access}{field.name}"
        if field.kind in ("pointer", "text"):
            continue
        if field.kind == "number":
            fill_element(out, ("number", field.signed), target)
        elif field.kind == "bool":
            fill_element(out, ("bool",), target)
        elif field.kind == "string":
            fill_element(out, ("string",), target)
        elif field.kind == "record":
            fill_element(out, ("record", field.record), target)
        elif field.kind == "anonymous":
            fill_values(out, field.fields, f"{access}{field.name}.")
        elif field.kind == "array":
            fill_array(out, field, target)


def fill_array(out, field, target):
    """An array inside the record, item by item (each dimension a loop)."""
    item = target
    for dimension in range(len(field.dims)):
        index = f"index{dimension}"
        out.open(f"for (size_t {index} = 0; {index} < sizeof {item} / sizeof {item}[0]; {index}++)")
        item = f"{item}[{index}]"
    fill_element(out, field.element, item)
    for _ in field.dims:
        out.close()


def count_fields(fields):
    """Step 2: the numbers the pointers' counts read, in the order they are first read."""
    numbers = {field.name for field in fields if field.kind in ("number", "bool")}
    counted = []
    for field in fields:
        if field.kind in ("pointer", "text"):
            for name in re.findall(r"\br->(\w+)", field.count):
                if name in numbers and name not in counted:
                    counted.append(name)
    return counted


def fill_pointers(out, fields):
    """Step 4: each pointer the hook left NULL, its items filled."""
    for field in fields:
        if field.kind not in ("pointer", "text"):
            continue
        target = f"record->{field.name}"
        count = count_expression(field.count, "record")
        if field.kind == "text":
            out.open(f"if (!{target})")
            out.line(f"{target} = fill_text(fill, (size_t)({count}));")
            out.close()
            continue
        out.open(f"if (!{target})")
        out.line(f"size_t count = (size_t)({count});")
        separator = "" if field.item_type.endswith("*") else " "
        out.line(f"{field.item_type}{separator}*items = fill_items(count, sizeof *items);")
        out.line("")
        out.open("for (size_t index = 0; index < count; index++)")
        fill_element(out, field.element, "items[index]")
        out.close()
        out.line(f"{target} = items;")
        out.close()


def write_filler(model, hooks, path):
    out = Writer()
    out.line("/* fill.c: GENERATED by tests/emit/tables.py from the table headers; do not edit. */")
    out.line('#include "check.h"')
    out.line("")
    for name in model.records:
        if name not in ROOTS:
            out.line(f"static void fill_{name}(Fill *fill, {name} *record);")
    for name in sorted(hooks):
        out.line(f"void poke_{name}(Fill *fill, {name} *record);")
    for name, fields in model.records.items():
        out.line("")
        storage = "" if name in ROOTS else "static "
        out.open(f"{storage}void fill_{name}(Fill *fill, {name} *record)")
        fill_values(out, fields, "")
        for count, field_name in enumerate(count_fields(fields), 2):
            out.line(f"record->{field_name} = {count};")
        if name in hooks:
            out.line(f"poke_{name}(fill, record);")
        fill_pointers(out, fields)
        out.close()
    out.save(path)


def main(arguments):
    if len(arguments) != 4:
        print("usage: tables.py AST COUNTS OUT", file=sys.stderr)
        return 2
    with open(arguments[1], encoding="utf-8") as file:
        unit = json.load(file)
    try:
        counts = Counts(arguments[2])
        model = Model(Ast(unit), counts)
    except GeneratorError as error:
        print(f"tables.py: {error}", file=sys.stderr)
        return 1
    write_comparator(model, arguments[3] + "/compare.c")
    write_filler(model, counts.hooks, arguments[3] + "/fill.c")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
