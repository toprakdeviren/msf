#!/usr/bin/env python3
"""Amalgamate include/msf.h into a standalone single-file build/include/msf.h:
  - Extracts pure Swift vocabulary enums from build/gen/swift.gen.h and
    build/gen/swift_syntax.gen.h into build/internal/msf/swift_vocab.gen.h
    (so include/msf.h is itself valid C/C++ directly in IDEs).
  - Inlines `#include "msf/records.h"` and `#include "msf/swift_vocab.gen.h"`
    into build/include/msf.h for single-header distribution.
  - Emits exact public symbol export lists for static-archive symbol isolation.
"""

import os
import re
import sys
import tempfile


def extract_records(path: str) -> str:
    with open(path, "r", encoding="utf-8") as f:
        lines = f.readlines()
    out = [line for line in lines if not line.strip().startswith("#include <")]
    text = "".join(out)
    idx = text.find("#ifndef MSF_RECORDS_DEFINED")
    if idx >= 0:
        text = text[idx:]
    return text.rstrip()


def extract_vocab(path: str) -> str:
    with open(path, "r", encoding="utf-8") as f:
        lines = f.readlines()
    out = []
    for line in lines:
        s = line.strip()
        if (
            s.startswith("#ifndef ")
            or s.startswith("#define ")
            or s.startswith("#endif")
            or s.startswith('#include "msf/')
            or s.startswith("extern MSF_API const Msf")
            or s.startswith("/* swift")
        ):
            continue
        out.append(line)
    return "".join(out).strip()


def extract_exports(header_text: str) -> list[str]:
    names = []
    for m in re.finditer(r"\bMSF_API\b[^;]*?\b(msf_[a-z0-9_]+)\s*\(", header_text):
        name = m.group(1)
        if name not in names:
            names.append(name)
    return sorted(names)


def write_atomic(path: str, content: str) -> None:
    out_dir = os.path.dirname(path) or "."
    os.makedirs(out_dir, exist_ok=True)
    fd, tmp_path = tempfile.mkstemp(prefix=".msf_amalg.", dir=out_dir)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(content)
        os.replace(tmp_path, path)
    except Exception:
        if os.path.exists(tmp_path):
            os.unlink(tmp_path)
        raise


def main() -> int:
    if len(sys.argv) != 9:
        sys.stderr.write(
            "usage: amalgamate_header.py <include/msf.h> <records.h> <swift.gen.h> "
            "<swift_syntax.gen.h> <out/swift_vocab.gen.h> <out/msf.h> "
            "<out/exports.darwin> <out/exports.elf>\n"
        )
        return 2

    (
        src_hdr,
        rec_path,
        lex_path,
        parse_path,
        vocab_out,
        amalg_out,
        darwin_out,
        elf_out,
    ) = sys.argv[1:9]

    vocab_body = (
        extract_vocab(lex_path) + "\n\n" + extract_vocab(parse_path)
    )
    vocab_header = (
        "/* swift_vocab.gen.h — pure Swift lexer/parser vocabulary enums "
        "(extracted from lxc output). */\n"
        "#ifndef MSF_SWIFT_VOCAB_GEN_H\n"
        "#define MSF_SWIFT_VOCAB_GEN_H\n\n"
        + vocab_body
        + "\n\n#endif /* MSF_SWIFT_VOCAB_GEN_H */\n"
    )
    write_atomic(vocab_out, vocab_header)

    with open(src_hdr, "r", encoding="utf-8") as f:
        text = f.read()

    records_body = extract_records(rec_path)
    inc_records = '#include "msf/records.h"'
    inc_vocab = '#include "msf/swift_vocab.gen.h"'
    if inc_records not in text or inc_vocab not in text:
        sys.stderr.write("error: expected #include directives not found in include/msf.h\n")
        return 1

    amalgamated = (
        text.replace(inc_records, records_body, 1)
            .replace(inc_vocab, vocab_body, 1)
    )
    write_atomic(amalg_out, amalgamated)

    exports = extract_exports(amalgamated)
    write_atomic(darwin_out, "".join(f"_{n}\n" for n in exports))
    write_atomic(elf_out, "".join(f"{n}\n" for n in exports))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
