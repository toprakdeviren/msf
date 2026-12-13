# MSF — MiniSwift Frontend

**An independent, spec-driven Swift frontend written in C11.**

MSF is an embeddable library for compilers, language tools, and applications that need to understand Swift source code. It provides lexical analysis, parsing, and semantic analysis through a unified C API.

No LLVM. No code generation backend. No runtime. Just the frontend.

Rather than embedding language definitions directly into the frontend engines, MSF describes lexical, syntactic, and structural semantic rules in declarative specifications. A dedicated specification compiler generates the tables consumed by the frontend, while algorithmic engines handle name resolution, type inference, overload resolution, and conformance analysis.

The result is more than a syntax tree: it includes structured semantic information that downstream consumers can inspect without having to reconstruct the frontend's decisions.

## Quick start

```sh
git clone https://github.com/toprakdeviren/msf.git
cd msf
make
```

Analyze a Swift source file:

```sh
./build/msf main.swift
```

Or embed MSF directly in a C application:

```c
#include <msf.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    const char *source = "let answer = 42\n"
                         "answer = 43\n";

    const MsfResult *result = NULL;
    MsfError error;

    if (msf_analyze(msf_named_text("main.swift",
                                   source, strlen(source)),
                    NULL, &result, &error) != MSF_OK) {
        fprintf(stderr, "%s\n", error.message);
        return 1;
    }

    for (size_t i = 0; i < result->diagnostic_count; i++) {
        const MsfDiagnostic *d = &result->diagnostics[i];

        printf("%s:%u:%u: %s\n",
               d->path, d->line, d->column, d->message);
    }

    msf_result_free(result);
    return 0;
}
```

Compile and link:

```sh
cc -std=c11 -Ibuild/include hello.c build/libmsf.a -lm -lpthread
```

One public header. One static library. No separate dependency installation.

## Architecture

MSF separates the description of a language from the mechanisms used to analyze it.

```mermaid
flowchart TD
    subgraph Build["Build time"]
        LX["Lexer specifications (.lx)"]
        SY["Parser specifications (.syntax)"]
        SC["Semantic specifications (.scope)"]

        LX --> LXC["lxc — Specification compiler"]
        SY --> LXC
        SC --> LXC

        LXC --> LT["Lexer tables"]
        LXC --> PT["Parser tables"]
        LXC --> ST["Semantic rule tables"]
    end

    subgraph Frontend["Analysis time"]
        SOURCE["Swift source"] --> L["Lexer"]
        L --> P["Parser"]
        P --> S["Semantic analysis"]
        S --> RESULT["Analysis result"]

        CONTEXT["Modules, SDK interfaces, configuration"] --> S
    end

    LT -.-> L
    PT -.-> P
    ST -.-> S
```

### Language specifications

Swift's lexical, syntactic, and structural semantic definitions live under [`spec/swift/`](spec/swift/).

These specifications describe token patterns, lexical modes, grammar productions, syntax tree structure, scope boundaries, declaration visibility, and semantic rules.

### Specification compiler

`lxc`, located in [`tools/lxc/`](tools/lxc/), compiles the specifications into C tables during the build.

The specification languages themselves are described in [`spec/formats/`](spec/formats/). The compiler reads these formats using its own generated bootstrap tables, maintained in [`tools/lxc/boot/`](tools/lxc/boot/).

The bootstrap fixed point can be checked with:

```sh
make check-boot
```

### Frontend engines

The lexer and parser execute generated tables rather than relying on a conventional collection of handwritten Swift grammar productions.

Semantic analysis combines generated structural rules with algorithmic engines responsible for:

- Name binding and declaration lookup
- Type representation and inference
- Constraint solving and overload resolution
- Generic substitution
- Type conversions
- Protocol conformance and witness resolution
- Semantic validation and diagnostics

Declarative rules describe language knowledge where appropriate. Algorithms remain algorithms.

### Frontend driver

The driver coordinates source inputs, analysis stages, module boundaries, imports, SDK interfaces, module indexes, conditional compilation, and parallel processing.

The public API exposes the resulting syntax and semantic information without exposing the internal machinery of the frontend.

## Language specifications

The following excerpts illustrate how language definitions are represented in MSF.

### Lexer — `.lx`

Token patterns are expressed independently of the scanning engine:

```text
pattern identifier   = ident_head ident_char*
pattern operator_run = operator_head operator_char* | '.' (operator_char | '.')*
pattern dec          = decimal_digit (decimal_digit | '_')*
```

Lexical modes describe state transitions, token emission, and diagnostics. For example, string interpolation:

```text
mode interp_line
  '('      -> emit punct.lparen, push paren_line
  ')'      -> emit interp_end, pop
  nl | eof -> emit interp_end.unterminated empty,
              diag interp_no_close at open, pop, rescan
  include code_rules
  include curly_interp
  hold diagnostics
```

See [`spec/swift/lexer/`](spec/swift/lexer/).

### Parser — `.syntax`

Grammar rules describe syntax productions, named nodes, labeled fields, and contextual parsing behavior:

```text
rule type_decl -> node TypeDecl =
    decl_head (^'struct' type_rest
             | ^'class'  with in_class type_rest
             | ^'actor'  with in_actor type_rest
             | ^'enum'   with in_enum  type_rest)
  | decl_head ^'protocol' name:name generics:primary_associated?
      inheritance:protocol_inheritance? where:where_clause?
      members:with requirements members

rule type_rest =
    name:name generics:generic_params? inheritance:inheritance?
    where:where_clause? members:without requirements members
```

The grammar defines not only which constructs are recognized, but also how their syntax trees are structured.

See [`spec/swift/parser/`](spec/swift/parser/).

### Semantic rules — `.scope`

Structural semantic rules describe scopes, declaration visibility, synthesized members, and validation behavior:

```text
scope File unordered
scope Func unordered over generics params thrown result where body
scope If ordered over conditions then

declare Func name everywhere overloads
declare Binding pattern as pattern after Binding past value
declare OptionalBinding pattern as pattern after OptionalBinding
  except Guard else hides refers without value
```

Rules can also describe synthesized property wrapper members:

```text
twins Var "_" when Attribute value "wrappedValue"
twins Var "$" when Attribute value "wrappedValue" member "projectedValue"
```

And semantic restrictions:

```text
inherits 'class' from final diag inherit_final
```

These rules are consumed by the semantic engines. They complement, rather than replace, the algorithms required for type checking and constraint solving.

See [`spec/swift/sema/`](spec/swift/sema/).

## Public API

Applications include a single public header:

```c
#include <msf.h>
```

The three analysis entry points share the same input, options, error, and result model:

```c
msf_lex(input, options, &result, &error);
msf_parse(input, options, &result, &error);
msf_analyze(input, options, &result, &error);
```

Choose the analysis stage you need. There is no mandatory session or builder object.

### Inputs

Inputs are lightweight value descriptors. They can represent source text, files, directories, or collections of other inputs.

```c
msf_text(source, length)
msf_named_text("main.swift", source, length)
msf_file("main.swift")
msf_directory("Sources")
msf_inputs(items, count)
```

Module boundaries can be specified explicitly:

```c
MsfInput modules[] = {
    msf_module("Core", msf_directory("Sources/Core")),
    msf_module("App",  msf_directory("Sources/App"))
};

MsfInput input = msf_inputs(modules, 2);
```

A directory is a source input, not a package manager or project dependency resolver.

### Options

`MsfOptions` controls analysis configuration, including:

- Swift language mode and concurrency checking
- Library parsing mode
- SDK interfaces and module indexes
- Target platform and conditional compilation
- Worker count
- Diagnostics-only analysis

Pass `NULL` to use the default configuration.

### Results

The result contains per-file source information, tokens, syntax trees, diagnostics, and semantic records.

Semantic information includes:

| Category | Information |
| --- | --- |
| Types | Inferred types, function types, generic types |
| Declarations | Identity, ownership, visibility, declared types |
| References | Name resolution and declaration candidates |
| Decisions | Overload selection and resolution state |
| Substitutions | Generic parameter bindings |
| Calls | Argument-to-parameter mappings |
| Conversions | Source and destination types, conversion relationships |
| Conformances | Protocol requirements, witnesses, associated type bindings |
| Literals | Literal values and string interpolation |
| Additional records | Captures, accesses, wrappers, overrides, opaque types, pattern tests |

The API provides read-only result data and queries for semantic information that requires interpretation of internal storage.

For example:

```c
MsfType type = msf_node_type(file, node);
```

The public header documents the available queries and their contracts.

### Errors and ownership

Analysis completion and source-code validity are separate concepts.

`MSF_OK` means that the requested analysis completed successfully. It does not mean that the Swift source contains no errors. Source errors are reported through diagnostics.

The result owns its associated analysis data. Result-backed pointers, strings, types, and declaration identities must not outlive the result.

Release the entire result with:

```c
msf_result_free(result);
```

See [`examples/`](examples/) for complete C examples.

## Modules and SDK interfaces

MSF supports analysis across multiple source files and explicitly defined modules.

Files retain their own source buffers, tokens, syntax trees, and diagnostics while participating in shared module analysis.

External declarations can be loaded from textual Swift module interfaces (`.swiftinterface`) or serialized module indexes (`.lxmodule`).

This allows module information to be separated from the analysis environment. An SDK does not need to be embedded into the frontend library.

Resolving external modules requires the corresponding interface or index information. MSF does not provide implementations of the imported frameworks.

## Command-line interface

```sh
# Analyze source
./build/msf main.swift

# Parse without semantic analysis
./build/msf -parse main.swift

# Inspect tokens
./build/msf -lex main.swift

# Dump the syntax tree
./build/msf -dump-parse main.swift

# Inspect expression types
./build/msf -dump-types -sdk /path/to/sdk main.swift

# Analyze multiple files in one module
./build/msf -module-name App a.swift b.swift

# Analyze using multiple workers
./build/msf -j 4 App/*.swift
```

Diagnostics are written to standard error; inspection output is written to standard output.

## Building and testing

### Requirements

- A C11 compiler
- Make
- Python 3 for public header amalgamation
- Emscripten for WebAssembly builds

The required Unicode processing components are included in [`third_party/decoder/`](third_party/decoder/). No separate Decoder installation is necessary.

### Build

```sh
make
```

Main build artifacts:

| Artifact | Description |
| --- | --- |
| `build/include/msf.h` | Self-contained public C header |
| `build/libmsf.a` | Static frontend library |
| `build/msf` | Command-line frontend |
| `build/wasm/libmsf.a` | WebAssembly library, built separately |

Install the native library, header, and CLI:

```sh
make install PREFIX=/usr/local
```

Build for WebAssembly:

```sh
make wasm
```

Internal frontend and vendored dependency symbols are isolated from the native public library interface.

### Platform status

| Platform | Status |
| --- | --- |
| macOS | Native build, installation, and test execution verified |
| Linux | Native build configuration provided; current release verification pending |
| WebAssembly | Emscripten build verified; runtime verification pending |

The public header supports C and C++ consumers.

### Tests

```sh
make check
```

Individual test targets cover lexer behavior, parsing, specification compilation, bootstrap consistency, semantic analysis, solver invariants, module analysis, and the public API.

```sh
make check-boot
make check-emit
make test-lxc
make test-parse
make test-frontend
make test-cli
make test-solve-invariants
```

Tests that require SDK interfaces can be run with:

```sh
make test-sema SDK_DIR=/path/to/sdk
```

SDK-dependent tests are skipped when the required SDK information is unavailable.

## Current status

MSF is under active development. Its goal is to model Swift language behavior accurately and expose the resulting semantic decisions through a reusable frontend.

Full compatibility with `swiftc` is not claimed. Known parser and semantic analysis failures remain in the test suite.

MSF does not currently provide:

- SIL, LLVM IR, or machine code generation
- A Swift runtime or framework implementations
- SwiftPM or Xcode project dependency resolution
- Complete Swift language and SDK compatibility

This release replaces the previous handwritten frontend architecture with a specification-driven design. The public C API and library layout have changed and are not source-compatible with the previous release.

## Project structure

```text
spec/
  formats/       Specification language definitions
  swift/
    lexer/       Swift lexical specifications
    parser/      Swift grammar specifications
    sema/        Swift semantic specifications

tools/
  lxc/           Specification compiler and bootstrap tables
  msfdump/       Frontend inspection and testing tools

src/
  lexer/         Lexical analysis engine
  parser/        Parsing engine
  sema/          Semantic analysis engines
  driver/        Analysis and module coordination
  api/           Public API implementation
  internal/      Internal interfaces

include/         Public header source
cli/             Command-line frontend
examples/        C API examples
tests/           Test suites and fixtures
third_party/     Vendored dependencies
```

Generated frontend tables and the amalgamated public header are produced during the build.

## License

MSF is released under the [MIT License](LICENSE).

The vendored Decoder components include their own [license](third_party/decoder/LICENSE), [notices](third_party/decoder/NOTICE), and [source provenance](third_party/decoder/PROVENANCE.txt).
