# MSF: a Swift frontend whose engines know no Swift, only the tables made of spec/swift
#
# include/msf.h the single public C API header (amalgamated into build/include/msf.h)
# src/          the engines: lexer/, parser/ (each with messages.c: what its diagnostics
#               say), sema/ (names bound, types; names.c: the table of names); driver/: the
#               session (modules, imports, the SDK, the passes); api/: the public C API;
#               internal/msf/, common.h and the internal.h files are internal to the build
# spec/         the rules: swift/{lexer,parser,sema}, and formats/ (the .lx, .syntax and .scope
#               formats themselves)
# tools/lxc/    the spec compiler, a host program: spec/swift -> build/gen/swift*.gen.{c,h};
#               boot/: the tables it reads its own input with, made by lxc itself (`make boot`)
# cli/          msf: the frontend on the command line (-typecheck, -parse, -lex, -dump-parse,
#               -dump-types), what a user runs; a consumer of the library like any other
# tools/msfdump/ a development driver: the library's tables and session over sources, printed
# examples/     programs that use build/include/msf.h and build/libmsf.a alone
# build/        libmsf.a, build/include/msf.h, build/msf, the tools; nothing kept
#
# libmsf.a embeds the vendored Decoder modules (third_party/decoder: utf8, scan, grapheme)
# with hidden/localized symbols; products link libmsf.a alone (no external Decoder needed).
VERSION  ?= 1.0.0
PREFIX   ?= /usr/local
# Optional directory of .swiftinterface files for SDK-backed tests and `make index`
SDK_DIR  ?= build/sdk/macos

# CC builds the library (and the tools that test it); HOST_CC builds lxc, which runs on this
# machine while the build does: CC=emcc still makes the tables with a native lxc
CC       ?= cc
HOST_CC  ?= cc
AR       ?= ar
CFLAGS   ?= -std=c11 -O2 -g -Wall -Wextra -Wno-unused-parameter
HOST_CFLAGS ?= $(CFLAGS)
DEPFLAGS := -MMD -MP
# the library's objects: every symbol hidden but MSF_API's (include/msf.h), then linked
# into one (PRELINK), where the hidden ones become local; on Linux objcopy makes them so
LIB_CFLAGS := -fvisibility=hidden
PRELINK  ?= $(CC) -r -nostdlib
UNAME_S  := $(shell uname -s)
ifeq ($(UNAME_S),Linux)
LOCALIZE ?= objcopy --keep-global-symbols=$(GEN)/msf_exports.elf
endif

GEN      := build/gen
OBJ      := build/obj
HOST     := build/host
PUBLIC_GEN := build/internal/msf
DECODER_DIR := third_party/decoder
DECODER_INC := -I$(DECODER_DIR)/utf8 -I$(DECODER_DIR)/scan -I$(DECODER_DIR)/grapheme
DECODER_SRC := $(sort $(wildcard $(DECODER_DIR)/*/*.c))
LDLIBS   += -lm -lpthread

ENGINE_CPPFLAGS := -Isrc/internal -Isrc -Isrc/sema $(DECODER_INC)
TOOL_CPPFLAGS   := $(ENGINE_CPPFLAGS) -Ibuild/internal -Ibuild/include -I$(GEN) -Itools/lxc -Itools/lxc/boot -Itools/msfdump

# the engines (lxc links them too) and the driver (the session: the library's alone)
ENGINE  := $(sort $(wildcard src/lexer/*.c src/parser/*.c src/sema/*.c src/sema/*/*.c))
DRIVER  := $(sort $(wildcard src/driver/*.c))
API     := $(sort $(wildcard src/api/*.c))
# lxc: common/ (shared), lexer/ (.lx), parser/ (.syntax), sema/ (.scope); main.c at the top
LXC_LIB := $(sort $(wildcard tools/lxc/common/*.c)) $(sort $(wildcard tools/lxc/lexer/*.c)) \
           $(sort $(wildcard tools/lxc/parser/*.c)) $(sort $(wildcard tools/lxc/sema/*.c))
# lxc reads .lx files with lx.lx's tables, .syntax files with syntax.syntax's and .scope files
# with sema.syntax's: all made by lxc itself; without them it is not built
BOOT    := tools/lxc/boot/lx.gen.c tools/lxc/boot/syntax_syntax.gen.c tools/lxc/boot/scope_syntax.gen.c
SWIFT_GEN := $(GEN)/swift.gen.c $(GEN)/swift_syntax.gen.c $(GEN)/swift_scope.gen.c
SWIFT_FAST := $(GEN)/swift_syntax_fast.gen.c
GEN_HDRS  := $(SWIFT_GEN:.c=.h)
PUBLIC_HDRS := $(GEN_HDRS:$(GEN)/%=$(PUBLIC_GEN)/%) build/include/msf.h
MSFDUMP  := tools/msfdump/main.c tools/msfdump/contract.c
EXAMPLES := $(basename $(notdir $(wildcard examples/*.c)))

all: build/libmsf.a build/msf build/msfdump $(EXAMPLES:%=build/examples/%)

# objects: $(OBJ) with CC, $(HOST) with HOST_CC; the generated tables are $(OBJ)/gen's
$(OBJ)/gen/%.o: $(GEN)/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LIB_CFLAGS) $(DEPFLAGS) $(ENGINE_CPPFLAGS) -I$(GEN) -c $< -o $@
$(OBJ)/third_party/%.o: third_party/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LIB_CFLAGS) $(DEPFLAGS) -I$(dir $<) -c $< -o $@
$(OBJ)/src/api/%.o: src/api/%.c $(PUBLIC_HDRS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LIB_CFLAGS) $(DEPFLAGS) $(ENGINE_CPPFLAGS) -Ibuild/internal -Ibuild/include -c $< -o $@
$(OBJ)/src/%.o: src/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LIB_CFLAGS) $(DEPFLAGS) $(ENGINE_CPPFLAGS) -c $< -o $@
$(OBJ)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(DEPFLAGS) $(TOOL_CPPFLAGS) -c $< -o $@
$(HOST)/%.o: %.c
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(DEPFLAGS) $(TOOL_CPPFLAGS) -c $< -o $@

LIB_OBJ := $(ENGINE:%.c=$(OBJ)/%.o) $(DRIVER:%.c=$(OBJ)/%.o) $(API:%.c=$(OBJ)/%.o) \
           $(DECODER_SRC:%.c=$(OBJ)/%.o) \
           $(SWIFT_GEN:$(GEN)/%.c=$(OBJ)/gen/%.o) $(SWIFT_FAST:$(GEN)/%.c=$(OBJ)/gen/%.o)
# the engines, the driver, the public API and the Swift tables as one object:
# ONLY symbols declared MSF_API in build/include/msf.h remain global; everything else is localized.
ifeq ($(UNAME_S),Darwin)
$(OBJ)/msf.o: $(LIB_OBJ) $(GEN)/msf_exports.darwin
	ld -r -exported_symbols_list $(GEN)/msf_exports.darwin -o $@ $(LIB_OBJ)
else
$(OBJ)/msf.o: $(LIB_OBJ) $(GEN)/msf_exports.elf
	$(PRELINK) -o $@ $(LIB_OBJ)
	$(if $(LOCALIZE),$(LOCALIZE) $@)
endif
build/libmsf.a: $(OBJ)/msf.o
	@rm -f $@
	$(AR) rcs $@ $<

# libmsf.a for WebAssembly (`make wasm`: build/wasm/libmsf.a): the same objects (including the
# vendored Decoder modules) built with emcc beside the native ones, the tables made by the
# native lxc. No threads: msf_jobs_run runs the files one after another (one core). A product
# gives its main thread a stack the parser's nesting needs (MsfParserOptions.max_depth: emcc
# -sSTACK_SIZE, its default 64 KB holds about 200 levels)
WASM_CC  ?= emcc
WASM_AR  ?= emar
WASM_CFLAGS ?= $(CFLAGS) -D_DEFAULT_SOURCE # (musl: POSIX's clock_gettime, stat)
WASM_OBJ := build/wasm/obj
WASM_LIB_OBJ := $(ENGINE:%.c=$(WASM_OBJ)/%.o) $(DRIVER:%.c=$(WASM_OBJ)/%.o) $(API:%.c=$(WASM_OBJ)/%.o) \
                $(DECODER_SRC:%.c=$(WASM_OBJ)/%.o) \
                $(SWIFT_GEN:$(GEN)/%.c=$(WASM_OBJ)/gen/%.o) \
                $(SWIFT_FAST:$(GEN)/%.c=$(WASM_OBJ)/gen/%.o)
$(WASM_OBJ)/third_party/%.o: third_party/%.c
	@mkdir -p $(@D)
	$(WASM_CC) $(WASM_CFLAGS) $(LIB_CFLAGS) $(DEPFLAGS) -I$(dir $<) -c $< -o $@
$(WASM_OBJ)/gen/%.o: $(GEN)/%.c
	@mkdir -p $(@D)
	$(WASM_CC) $(WASM_CFLAGS) $(LIB_CFLAGS) $(DEPFLAGS) $(ENGINE_CPPFLAGS) -I$(GEN) -c $< -o $@
$(WASM_OBJ)/src/api/%.o: src/api/%.c $(PUBLIC_HDRS)
	@mkdir -p $(@D)
	$(WASM_CC) $(WASM_CFLAGS) $(LIB_CFLAGS) $(DEPFLAGS) $(ENGINE_CPPFLAGS) -Ibuild/internal -Ibuild/include -c $< -o $@
$(WASM_OBJ)/src/%.o: src/%.c
	@mkdir -p $(@D)
	$(WASM_CC) $(WASM_CFLAGS) $(LIB_CFLAGS) $(DEPFLAGS) $(ENGINE_CPPFLAGS) -c $< -o $@
$(WASM_OBJ)/msf.o: $(WASM_LIB_OBJ)
	$(WASM_CC) -r -nostdlib -o $@ $^
build/wasm/libmsf.a: $(WASM_OBJ)/msf.o
	@rm -f $@
	$(WASM_AR) rcs $@ $<
wasm: build/wasm/libmsf.a $(PUBLIC_HDRS)

# lxc: the engines read its input, so it links them too, built for the host
$(HOST)/third_party/%.o: third_party/%.c
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(DEPFLAGS) -I$(dir $<) -c $< -o $@
LXC_OBJ := $(addprefix $(HOST)/,$(LXC_LIB:.c=.o) tools/lxc/main.o $(BOOT:.c=.o) $(ENGINE:.c=.o) $(DECODER_SRC:.c=.o))
build/lxc: $(LXC_OBJ)
	$(HOST_CC) $(HOST_CFLAGS) -o $@ $^ $(LDLIBS)

# Swift's spec, a folder per stage, each read as its files one after another by name. lxc
# publishes a pair whole or not at all, the header first and then the code, the target (see
# tools/lxc/main.c): a failed or killed run never leaves a new .gen.c beside an old .gen.h. So
# no .DELETE_ON_ERROR: there is nothing half-written to delete, and it would change every rule.
LEXER  := spec/swift/lexer
PARSER := spec/swift/parser
SEMA_SPEC := spec/swift/sema
LEXER_FILES  := $(wildcard $(LEXER)/*.lx)
PARSER_FILES := $(wildcard $(PARSER)/*.syntax)
SEMA_FILES   := $(wildcard $(SEMA_SPEC)/*.scope)

$(GEN)/swift.gen.c: $(LEXER_FILES) build/lxc
	@mkdir -p $(GEN)
	./build/lxc $(LEXER) swift SWIFT $(GEN)
$(GEN)/swift.gen.h: $(GEN)/swift.gen.c

$(GEN)/swift_syntax.gen.c: $(PARSER_FILES) $(LEXER_FILES) build/lxc
	@mkdir -p $(GEN)
	./build/lxc -p -O $(PARSER) $(LEXER) swift SWIFT $(GEN)
$(GEN)/swift_syntax.gen.h $(GEN)/swift_syntax_fast.gen.c: $(GEN)/swift_syntax.gen.c

$(GEN)/swift_scope.gen.c: $(SEMA_FILES) $(PARSER_FILES) $(LEXER_FILES) build/lxc
	@mkdir -p $(GEN)
	./build/lxc -n $(SEMA_SPEC) $(PARSER) $(LEXER) swift $(GEN)
$(GEN)/swift_scope.gen.h: $(GEN)/swift_scope.gen.c

# the internal generated headers (build/internal/msf/*.gen.h): token kinds and node kinds
$(PUBLIC_GEN)/%.gen.h: $(GEN)/%.gen.h
	@mkdir -p $(@D)
	cp $< $@

# amalgamate include/msf.h + shared records + Swift vocabulary into standalone build/include/msf.h
build/include/msf.h $(PUBLIC_GEN)/swift_vocab.gen.h $(GEN)/msf_exports.darwin $(GEN)/msf_exports.elf: include/msf.h src/internal/msf/records.h $(GEN)/swift.gen.h $(GEN)/swift_syntax.gen.h tools/amalgamate_header.py
	python3 tools/amalgamate_header.py include/msf.h src/internal/msf/records.h $(GEN)/swift.gen.h $(GEN)/swift_syntax.gen.h $(PUBLIC_GEN)/swift_vocab.gen.h build/include/msf.h $(GEN)/msf_exports.darwin $(GEN)/msf_exports.elf

# what includes the generated headers waits for them (the dependency files know only after)
$(MSFDUMP:%.c=$(OBJ)/%.o) $(EXAMPLES:%=$(OBJ)/examples/%.o): $(PUBLIC_HDRS)

MSFDUMP_OBJ := $(MSFDUMP:%.c=$(OBJ)/%.o) $(LXC_LIB:%.c=$(OBJ)/%.o) $(BOOT:%.c=$(OBJ)/%.o)
build/msfdump: $(MSFDUMP_OBJ) $(LIB_OBJ)
	$(CC) $(CFLAGS) -o $@ $(MSFDUMP_OBJ) $(LIB_OBJ) $(LDLIBS)

# Version stamp: becomes phony only when VERSION differs from the last built value,
# so incremental builds recompile build/msf immediately even within Make's 1-second clock.
VERSION_STAMP := $(GEN)/msf.version
ifneq ($(strip $(shell cat $(VERSION_STAMP) 2>/dev/null)),$(VERSION))
.PHONY: $(VERSION_STAMP)
endif
$(VERSION_STAMP):
	@mkdir -p $(@D)
	@printf '%s\n' '$(VERSION)' > $@

# msf, the command line: built against build/include/msf.h and build/libmsf.a ALONE
build/msf: cli/main.c build/libmsf.a build/include/msf.h $(VERSION_STAMP)
	$(CC) $(CFLAGS) -DMSF_VERSION='"$(VERSION)"' -Ibuild/include -o $@ $< build/libmsf.a $(LDLIBS)

# examples/NAME.c: built against build/include/msf.h and build/libmsf.a ALONE
build/examples/%: examples/%.c build/libmsf.a build/include/msf.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Ibuild/include -o $@ $< build/libmsf.a $(LDLIBS)

-include $(shell find build/obj build/host -name '*.d' 2>/dev/null)

install: build/libmsf.a build/msf build/include/msf.h
	mkdir -p $(PREFIX)/include $(PREFIX)/lib $(PREFIX)/bin
	cp build/include/msf.h $(PREFIX)/include/
	cp build/libmsf.a $(PREFIX)/lib/
	cp build/msf $(PREFIX)/bin/

# msfdump whose library allocations fail on request (tools/oom), with ASan and UBSan; check-oom
# fails each allocation of a few small scenarios in turn: none may crash or print a wrong result
OOM_FLAGS := -std=c11 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -Wno-unused-parameter
# the files by their path (sema/facts/nodes.c and sema/types/nodes.c are two objects); the tag
# each one's allocations count under (oom.c): 0 the lexer, 1 the parser, 2 sema and the names,
# 3 the driver and the messages
oom_obj = build/oom/$(subst /,_,$(patsubst src/%.c,%,$(1))).o
oom_tag = $(if $(filter src/lexer/%,$(1)),0,$(if $(filter src/parser/%,$(1)),1,$(if $(filter src/sema/%,$(1)),2,3)))
OOM_SRC := $(ENGINE) $(DRIVER)
build/msfdump.oom: build/msfdump tools/oom/oom.c tools/oom/oom.h
	@mkdir -p build/oom
	$(CC) $(OOM_FLAGS) -c tools/oom/oom.c -o build/oom/oom.o
	$(foreach f,$(OOM_SRC),$(CC) $(OOM_FLAGS) $(ENGINE_CPPFLAGS) -include tools/oom/oom.h \
	  -DOOM_TAG=$(call oom_tag,$(f)) -c $(f) -o $(call oom_obj,$(f)) &&) true
	$(CC) $(OOM_FLAGS) $(ENGINE_CPPFLAGS) -include tools/oom/oom.h -DOOM_TAG=1 \
	  -c $(SWIFT_FAST) -o build/oom/swift_syntax_fast.o
	$(CC) $(OOM_FLAGS) $(TOOL_CPPFLAGS) -o $@ $(MSFDUMP) $(LXC_LIB) build/oom/oom.o \
	  $(foreach f,$(OOM_SRC),$(call oom_obj,$(f))) build/oom/swift_syntax_fast.o $(BOOT) $(SWIFT_GEN) $(DECODER_SRC) $(LDLIBS)

check-oom: build/msfdump.oom
	python3 tools/oom/sweep.py build/msfdump.oom build/oom

# lxc's own tables: `boot` rewrites them; `check-boot` makes them again with the lxc they
# built and checks nothing changes: lx.lx read with lx.lx's tables, syntax.syntax parsed with
# syntax.syntax's (fixed points).
boot: build/lxc
	./build/lxc spec/formats/lx.lx lx LX tools/lxc/boot
	./build/lxc -p spec/formats/syntax.syntax spec/formats/lx.lx syntax SYN tools/lxc/boot
	./build/lxc -p spec/formats/sema.syntax spec/formats/lx.lx scope SCP tools/lxc/boot
	$(MAKE) -B build/lxc  # -B: the tables may be as new as it to make's one-second clock

check-boot: build/lxc
	@mkdir -p build/boot
	@./build/lxc spec/formats/lx.lx lx LX build/boot
	@./build/lxc -p spec/formats/syntax.syntax spec/formats/lx.lx syntax SYN build/boot
	@./build/lxc -p spec/formats/sema.syntax spec/formats/lx.lx scope SCP build/boot
	@fail=0; for f in lx.gen.c lx.gen.h syntax_syntax.gen.c syntax_syntax.gen.h \
	                  scope_syntax.gen.c scope_syntax.gen.h; do \
	  cmp -s build/boot/$$f tools/lxc/boot/$$f || { echo "FAIL tools/lxc/boot/$$f differs: diff build/boot tools/lxc/boot"; fail=1; }; \
	done; [ $$fail = 0 ] && echo "ok   boot/lx.gen.*, boot/syntax_syntax.gen.* are fixed points;" \
	  "boot/scope_syntax.gen.* as lxc makes it"; exit $$fail

# tests/lex/NAME.swift through the built-in Swift tables, against tests/lex/NAME.out.
# `make golden` writes the .out files: read the diff before you keep it.
TESTS := $(wildcard tests/lex/*.swift)

# What the Swift tests cannot reach (another spec's modes, a caller's marks): tests/lx/NAME.src,
# trivia too, through tests/lx/NAME.lx (compiled as it runs) or the built-in Swift tables when
# there is none, with the marks of tests/lx/NAME.hints (LX_HINTS=a,b) when there is one;
# against tests/lx/NAME.out.
LX_TESTS := $(wildcard tests/lx/*.src)
lx_test = n=$$(basename $$t .src); tables=--swift; hints=; \
  if [ -f tests/lx/$$n.lx ]; then tables=tests/lx/$$n.lx; fi; \
  if [ -f tests/lx/$$n.hints ]; then hints=$$(cat tests/lx/$$n.hints); fi; \
  LX_HINTS=$$hints ./build/msfdump -a $$tables $$t

# tests/lexer/NAME.c: the lexer's API used by a program (build/tests/lexer_NAME, linked with
# libmsf.a and the Swift tables): what a source cannot show (a small thread stack, a result
# used twice); each prints its own `ok` / `FAIL` lines
LEXER_API_TESTS := $(patsubst tests/lexer/%.c,build/tests/lexer_%,$(wildcard tests/lexer/*.c))
build/tests/lexer_%: tests/lexer/%.c $(LIB_OBJ) $(PUBLIC_HDRS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Isrc/internal -Ibuild/internal $(DECODER_INC) -o $@ $< $(LIB_OBJ) $(LDLIBS)

test: build/msfdump $(LEXER_API_TESTS)
	@fail=0; for t in $(LEXER_API_TESTS); do ./$$t || fail=1; done; \
	for t in $(TESTS); do n=$$(basename $$t .swift); \
	  ./build/msfdump --swift $$t > build/$$n.got 2>&1; \
	  if [ ! -f tests/lex/$$n.out ]; then echo "new  $$t (no tests/lex/$$n.out yet)"; \
	  elif diff -u tests/lex/$$n.out build/$$n.got > build/$$n.diff; then echo "ok   $$t"; \
	  else echo "FAIL $$t (build/$$n.diff)"; fail=1; fi; done; \
	for t in $(LX_TESTS); do $(lx_test) > build/lx_$$n.got 2>&1; \
	  if [ ! -f tests/lx/$$n.out ]; then echo "new  $$t (no tests/lx/$$n.out yet)"; \
	  elif diff -u tests/lx/$$n.out build/lx_$$n.got > build/lx_$$n.diff; then echo "ok   $$t"; \
	  else echo "FAIL $$t (build/lx_$$n.diff)"; fail=1; fi; done; exit $$fail

golden: build/msfdump
	@for t in $(TESTS); do n=$$(basename $$t .swift); \
	  ./build/msfdump --swift $$t > tests/lex/$$n.out 2>&1; echo "wrote tests/lex/$$n.out"; done; \
	for t in $(LX_TESTS); do $(lx_test) > tests/lx/$$n.out 2>&1; echo "wrote tests/lx/$$n.out"; done

# tests/lxc/NAME.sh: lxc as a program (its output files and paths, the files it reads, the
# .syntax and .scope compilers, whether what it writes compiles), run with LXC (build/lxc), ROOT
# (this checkout), TMP (its own empty folder, build/lxc_tests/NAME) and CC (the host's compiler)
# set; its output against tests/lxc/NAME.expect
LXC_TESTS := $(wildcard tests/lxc/*.sh)
test-lxc: build/lxc
	@fail=0; for t in $(LXC_TESTS); do n=$$(basename $$t .sh); tmp=$$PWD/build/lxc_tests/$$n; \
	  if [ -e $$tmp ]; then mv $$tmp $$tmp.old.$$$$; fi; mkdir -p $$tmp; \
	  LXC=$$PWD/build/lxc ROOT=$$PWD TMP=$$tmp CC='$(HOST_CC)' sh $$t > build/lxc_$$n.got 2>&1; \
	  if [ ! -f tests/lxc/$$n.expect ]; then echo "new  $$t (no tests/lxc/$$n.expect yet)"; \
	  elif diff -u tests/lxc/$$n.expect build/lxc_$$n.got > build/lxc_$$n.diff; then echo "ok   $$t"; \
	  else echo "FAIL $$t (build/lxc_$$n.diff)"; fail=1; fi; done; exit $$fail

# lxc's writers (tests/emit): the C lxc_emit, syntax_emit and scope_emit wrote (Swift's tables,
# boot/'s), compiled, against the tables lxc makes in memory, field by field; the fields are read
# from the table headers by clang (skipped without it), so none is listed by hand
check-emit: build/msfdump
	@CC='$(CC)' CFLAGS='$(CFLAGS)' CPPFLAGS='$(TOOL_CPPFLAGS)' \
	  LXC_OBJECTS='$(LXC_LIB:%.c=$(OBJ)/%.o) $(BOOT:%.c=$(OBJ)/%.o)' LIBS='$(LIB_OBJ) $(LDLIBS)' \
	  LEXER='$(LEXER)' PARSER='$(PARSER)' SEMA='$(SEMA_SPEC)' sh tests/emit/run.sh

# tests/linear/NAME.sh N: a source of N units, of an input that once took quadratic time, run
# through msfdump with the arguments of tests/linear/NAME.args ({file}: the source, {list}: a
# list of it) at 2000 and at 16000 units: FAIL when the larger takes over 24 times as long
# (linear work: about 8, quadratic: 64)
LINEAR_TESTS := $(wildcard tests/linear/*.sh)
test-linear: build/msfdump
	@python3 -I tests/linear/run.py ./build/msfdump build/linear $(LINEAR_TESTS)

# tests/sema/NAME.swift (one file) and NAME.list (a module's files): the names' diagnostics (msfdump -pd, LX_SDK=$(SDK_DIR): a call is
# reported only when all a file imports is known), against tests/sema/NAME.diags; skipped
# without the SDK's interfaces
SEMA_TESTS := $(wildcard tests/sema/*.swift)
test-sema: build/msfdump
	@if [ ! -d $(SDK_DIR) ]; then echo "skip tests/sema (no $(SDK_DIR))"; exit 0; fi; \
	fail=0; for t in $(SEMA_TESTS); do n=$$(basename $$t .swift); echo $$t > build/sema_$$n.txt; \
	  LX_SDK=$(SDK_DIR) ./build/msfdump -pd --swift -l build/sema_$$n.txt > build/sema_$$n.got 2>&1; \
	  if [ ! -f tests/sema/$$n.diags ]; then echo "new  $$t (no tests/sema/$$n.diags yet)"; \
	  elif diff -u tests/sema/$$n.diags build/sema_$$n.got > build/sema_$$n.diff; then echo "ok   $$t"; \
	  else echo "FAIL $$t (build/sema_$$n.diff)"; fail=1; fi; done; \
	for t in $(wildcard tests/sema/*.list); do n=$$(basename $$t .list); \
	  LX_SDK=$(SDK_DIR) ./build/msfdump -pd --swift -l $$t > build/sema_$$n.got 2>&1; \
	  if diff -u tests/sema/$$n.diags build/sema_$$n.got > build/sema_$$n.diff; then echo "ok   $$t"; \
	  else echo "FAIL $$t (build/sema_$$n.diff)"; fail=1; fi; done; exit $$fail

# tests/contract/NAME.swift (NAME.list: a module's files): what the API gives a compiler's back
# end (msfdump -pr: tools/msfdump/contract.c), against tests/contract/NAME.expect
CONTRACT_TESTS := $(wildcard tests/contract/*.swift)
test-contract: build/msfdump
	@if [ ! -d $(SDK_DIR) ]; then echo "skip tests/contract (no $(SDK_DIR))"; exit 0; fi; \
	fail=0; for t in $(CONTRACT_TESTS); do n=$$(basename $$t .swift); echo $$t > build/contract_$$n.txt; \
	  LX_SDK=$(SDK_DIR) ./build/msfdump -pr --swift -l build/contract_$$n.txt > build/contract_$$n.got 2>&1; \
	  if diff -u tests/contract/$$n.expect build/contract_$$n.got > build/contract_$$n.diff; then echo "ok   $$t"; \
	  else echo "FAIL $$t (build/contract_$$n.diff)"; fail=1; fi; done; \
	for t in $(wildcard tests/contract/*.list); do n=$$(basename $$t .list); \
	  LX_SDK=$(SDK_DIR) ./build/msfdump -pr --swift -l $$t > build/contract_$$n.got 2>&1; \
	  if diff -u tests/contract/$$n.expect build/contract_$$n.got > build/contract_$$n.diff; then echo "ok   $$t"; \
	  else echo "FAIL $$t (build/contract_$$n.diff)"; fail=1; fi; done; exit $$fail

# examples/consume.c: the result read through the public header alone (a back end's way), its
# output against tests/api/consume.expect; then again with the index it made
test-api: build/examples/consume
	@if [ ! -d $(SDK_DIR) ]; then echo "skip test-api (no $(SDK_DIR))"; exit 0; fi; \
	rm -rf build/consume_index && mkdir -p build/consume_index; fail=0; for pass in parsed indexed; do \
	  ./build/examples/consume --sdk $(SDK_DIR) --index build/consume_index tests/api/sample.swift \
	    > build/consume_$$pass.got 2>&1; \
	  if diff -u tests/api/consume.expect build/consume_$$pass.got > build/consume_$$pass.diff; \
	  then echo "ok   test-api ($$pass)"; else echo "FAIL test-api ($$pass: build/consume_$$pass.diff)"; fail=1; fi; \
	done; exit $$fail

# the indexes a compiler with no SDK loads (MsfOptions.module_index alone: no interface beside
# it): INDEX_MODULES' and what they import, into build/index. Swift's synthesized interface holds
# _Concurrency's and _StringProcessing's declarations too; theirs are for an `import` of them.
INDEX_MODULES ?= Swift _Concurrency _StringProcessing
index: build/msfdump
	@mkdir -p build/index && rm -f build/index/*.lxmodule && \
	for m in $(INDEX_MODULES); do echo "import $$m"; done > build/index_imports.swift && \
	echo build/index_imports.swift > build/index_imports.txt && \
	LX_INDEX=build/index LX_SDK=$(SDK_DIR) ./build/msfdump -pd --swift -l build/index_imports.txt && \
	ls build/index

# a module index (LX_INDEX: msf_module_save, msf_module_load) made of the SDK's interfaces, then
# read instead of them: tests/sema's diagnostics and tests/contract's records the same
test-index: build/msfdump
	@if [ ! -d $(SDK_DIR) ]; then echo "skip test-index (no $(SDK_DIR))"; exit 0; fi; \
	rm -rf build/index && mkdir -p build/index && ls tests/sema/*.swift > build/index_list.txt && \
	LX_SDK=$(SDK_DIR) ./build/msfdump -pd --swift -l build/index_list.txt > build/index_parsed.txt 2>&1 && \
	LX_INDEX=build/index LX_SDK=$(SDK_DIR) ./build/msfdump -pd --swift -l build/index_list.txt > /dev/null 2>&1 && \
	LX_INDEX=build/index LX_SDK=$(SDK_DIR) ./build/msfdump -pd --swift -l build/index_list.txt > build/index_loaded.txt 2>&1 && \
	if cmp -s build/index_parsed.txt build/index_loaded.txt; then echo "ok   test-index ($$(ls build/index | wc -l | tr -d ' ') modules)"; \
	else echo "FAIL test-index (build/index_parsed.txt, build/index_loaded.txt)"; exit 1; fi

# the public API (<msf.h>) through examples/, as a product would use it: hello's diagnostics
# against tests/frontend/hello.expect; frontend over tests/frontend's two modules (Shapes
# declares an operator App uses) against files.expect, and with the SDK against files_sdk.expect
FRONTEND_ARGS := --module Shapes tests/frontend/Shapes/Shapes.swift \
                 --module App tests/frontend/App/main.swift tests/frontend/App/broken.swift
build/tests/api: tests/frontend/api.c $(LIB_OBJ) $(PUBLIC_HDRS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Isrc/internal -Ibuild/internal $(DECODER_INC) -o $@ $< $(LIB_OBJ) $(LDLIBS)

build/tests/public_api: tests/frontend/public_api.c build/libmsf.a build/include/msf.h
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Ibuild/include -o $@ $< build/libmsf.a $(LDLIBS)

# solver rollback & lifetime invariants (Layer A: white-box C harness; Layer B: Swift reproducers)
SOLVE_TEST_OBJ := $(filter-out $(OBJ)/src/sema/solve/solve.o $(OBJ)/src/sema/solve/trial.o,$(LIB_OBJ))
build/tests/solve_invariants: tests/solve/invariants.c $(SOLVE_TEST_OBJ) $(PUBLIC_HDRS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(ENGINE_CPPFLAGS) -Ibuild/internal -I$(GEN) -o $@ $< $(SOLVE_TEST_OBJ) $(LDLIBS)

test-solve-invariants: build/tests/solve_invariants
	@./build/tests/solve_invariants

test-solve-rollback: build/tests/solve_invariants build/msfdump
	@fail=0; sdk=; if [ -d $(SDK_DIR) ]; then sdk=$(SDK_DIR); fi; \
	  ./build/tests/solve_invariants $$sdk || fail=1; \
	  sh tests/solve/run_reproducers.sh ./build/msfdump $(SDK_DIR) build/solve_rollback || fail=1; \
	  exit $$fail

test-frontend: build/examples/hello build/examples/frontend build/tests/api build/tests/public_api
	@fail=0; sdk=; if [ -d $(SDK_DIR) ]; then sdk="$(SDK_DIR) build/frontend_index"; \
	  mkdir -p build/frontend_index; fi; ./build/tests/api $$sdk || fail=1; \
	./build/tests/public_api || fail=1; \
	./build/examples/hello > build/frontend_hello.got 2>&1; \
	if diff -u tests/frontend/hello.expect build/frontend_hello.got > build/frontend_hello.diff; \
	then echo "ok   test-frontend (hello)"; else echo "FAIL test-frontend (hello: build/frontend_hello.diff)"; fail=1; fi; \
	./build/examples/frontend $(FRONTEND_ARGS) > build/frontend_files.got 2> /dev/null; \
	if diff -u tests/frontend/files.expect build/frontend_files.got > build/frontend_files.diff; \
	then echo "ok   test-frontend (modules)"; else echo "FAIL test-frontend (modules: build/frontend_files.diff)"; fail=1; fi; \
	if [ ! -d $(SDK_DIR) ]; then echo "skip test-frontend (SDK: no $(SDK_DIR))"; exit $$fail; fi; \
	./build/examples/frontend --sdk $(SDK_DIR) $(FRONTEND_ARGS) > build/frontend_sdk.got 2> /dev/null; \
	if diff -u tests/frontend/files_sdk.expect build/frontend_sdk.got > build/frontend_sdk.diff; \
	then echo "ok   test-frontend (modules, SDK)"; else echo "FAIL test-frontend (SDK: build/frontend_sdk.diff)"; fail=1; fi; \
	exit $$fail

# msf, the command line (tests/cli/cases.txt: a case a line, `name<TAB>arguments`): each case's
# stdout, stderr and exit status against tests/cli/NAME.expect; sdk-… cases need the SDK
test-cli: build/msf
	@sh tests/cli/run.sh ./build/msf build/cli | grep '^skip'; fail=0; \
	for t in $$(cut -f1 tests/cli/cases.txt); do [ -f build/cli/$$t ] || continue; \
	  if diff -u tests/cli/$$t.expect build/cli/$$t > build/cli/$$t.diff; then echo "ok   test-cli ($$t)"; \
	  else echo "FAIL test-cli ($$t: build/cli/$$t.diff)"; fail=1; fi; done; exit $$fail

# every check that needs nothing outside the repository but the SDK (those skip without it):
# each one's count of ok, FAIL and skipped; what failed listed again, the exit status 1
CHECKS := check-boot check-emit test test-lxc test-linear test-parse test-frontend test-cli test-sema test-contract test-api test-index test-solve-invariants
check: all
	@failed=; for c in $(CHECKS); do \
	  $(MAKE) -s $$c > build/check_$$c.log 2>&1 || failed="$$failed $$c"; \
	  printf '%-22s %3s ok %3s FAIL %3s skipped\n' $$c "$$(grep -c '^ok' build/check_$$c.log)" \
	    "$$(grep -c '^FAIL' build/check_$$c.log)" "$$(grep -c '^skip' build/check_$$c.log)"; done; \
	if [ -n "$$failed" ]; then echo "failed:$$failed (build/check_NAME.log)"; exit 1; fi

# tests/parse/NAME.swift through the built-in syntax tables, or through tests/parse/NAME.syntax
# (compiled as it runs) when there is one, against tests/parse/NAME.tree.
PARSE_TESTS := $(wildcard tests/parse/*.swift)
parse_syntax = syntax=--swift; if [ -f tests/parse/$$n.syntax ]; then syntax=tests/parse/$$n.syntax; fi

# tests/parse/fields.swift is written with each child's field (LX_FIELDS=1); tests/modules:
# a list with a module column, each file seeing the operators of what it imports
PARSER_API_TESTS := $(patsubst tests/parser/%.c,build/tests/parser_%,$(wildcard tests/parser/*.c))
build/tests/parser_%: tests/parser/%.c $(LIB_OBJ) $(PUBLIC_HDRS)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -Isrc/internal -Ibuild/internal $(DECODER_INC) -o $@ $< $(LIB_OBJ) $(LDLIBS)

test-parse: build/msfdump $(PARSER_API_TESTS)
	@fail=0; for t in $(PARSER_API_TESTS); do ./$$t || fail=1; done; \
	for t in $(PARSE_TESTS); do n=$$(basename $$t .swift); \
	  if [ $$n = fields ]; then fields=1; else fields=; fi; $(parse_syntax); \
	  LX_FIELDS=$$fields ./build/msfdump -p $$syntax $$t > build/$$n.tree 2>&1; \
	  if [ ! -f tests/parse/$$n.tree ]; then echo "new  $$t (no tests/parse/$$n.tree yet)"; \
	  elif diff -u tests/parse/$$n.tree build/$$n.tree > build/$$n.tree.diff; then echo "ok   $$t"; \
	  else echo "FAIL $$t (build/$$n.tree.diff)"; fail=1; fi; done; \
	./build/msfdump -pl --swift -l tests/modules/list.txt > build/modules.trees; \
	if diff -u tests/modules/list.trees build/modules.trees > build/modules.diff; then \
	  echo "ok   tests/modules/list.txt"; else echo "FAIL tests/modules (build/modules.diff)"; fail=1; fi; \
	./build/msfdump -nb --swift -l tests/scope/list.txt > build/scope.bind; \
	if diff -u tests/scope/list.bind build/scope.bind > build/scope.diff; then \
	  echo "ok   tests/scope/list.txt"; else echo "FAIL tests/scope (build/scope.diff)"; fail=1; fi; \
	exit $$fail

# tests/scope: names bound (spec/swift/sema)
golden-parse: build/msfdump
	@for t in $(PARSE_TESTS); do n=$$(basename $$t .swift); \
	  if [ $$n = fields ]; then fields=1; else fields=; fi; $(parse_syntax); \
	  LX_FIELDS=$$fields ./build/msfdump -p $$syntax $$t > tests/parse/$$n.tree 2>&1; \
	  echo "wrote tests/parse/$$n.tree"; done
	./build/msfdump -nb --swift -l tests/scope/list.txt > tests/scope/list.bind

clean:
	rm -rf build

.PHONY: all install index wasm check test-frontend test-cli test-solve-invariants test-solve-rollback \
        boot check-boot check-emit check-oom test test-lxc test-linear golden test-parse golden-parse \
        test-sema test-contract test-api test-index clean

-include Makefile.local
