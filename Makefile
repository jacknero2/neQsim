# Generic C++ Makefile
#
# Layout:
#   include/            public headers (include them as "sub/header.h")
#   src/<path>/main.cc  each directory containing a main.cc -> one executable
#                       named <path>; a main.cc directly in src/ is named
#                       after the project folder
#   *.cc in that dir    belong only to that executable (not subdirectories)
#   src/<other>/*.cc    every .cc NOT in a main.cc directory is shared code,
#                       compiled once and linked into every executable
#
# Usage:
#   make                    build all executables (debug)
#   make MODE=release       optimized build
#   make <path>             build one target, e.g. `make tools/foo`
#   make list               print discovered targets
#   make test               build and run every program under src/tests/
#   make clean

# ---------------------------------------------------------------- config
SRC_DIR   := src
INC_DIR   := include
MODE      ?= debug
BUILD_DIR := build/$(MODE)
OBJ_DIR   := $(BUILD_DIR)/obj
BIN_DIR   := $(BUILD_DIR)/bin

CXXSTD    := -std=c++20
WARNINGS  := -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
OPENMP    := -fopenmp

CPPFLAGS  += -I$(INC_DIR) -MMD -MP
CXXFLAGS  += $(CXXSTD) $(WARNINGS) $(OPENMP)
LDFLAGS   += $(OPENMP)
LDLIBS    +=

ifeq ($(MODE),release)
  # -march=native: use every instruction set this CPU supports (AVX2, FMA).
  CXXFLAGS += -O2 -DNDEBUG -march=native
else ifeq ($(MODE),debug)
  SANITIZE := -fsanitize=address,undefined -fno-omit-frame-pointer
  CXXFLAGS += -O0 -g3 $(SANITIZE)
  LDFLAGS  += $(SANITIZE)
else
  $(error MODE must be 'debug' or 'release', got '$(MODE)')
endif

# ------------------------------------------------------------- discovery
# src/studio (the Qt desktop app) needs Qt and is built by CMake only.
ALL_SRCS    := $(shell find $(SRC_DIR) -path $(SRC_DIR)/studio -prune -o \
                 -type f -name '*.cc' -print)
MAIN_DIRS   := $(patsubst %/main.cc,%,$(filter %/main.cc,$(ALL_SRCS)))

# Directory of a file, without the trailing slash
dir_of       = $(patsubst %/,%,$(dir $(1)))
# .cc files located directly in directory $(1) (not in its subdirectories)
srcs_in      = $(foreach f,$(ALL_SRCS),$(if $(filter $(1),$(call dir_of,$(f))),$(f)))
# Executable name for main directory $(1)
name_of      = $(if $(filter $(SRC_DIR),$(1)),$(notdir $(CURDIR)),$(patsubst $(SRC_DIR)/%,%,$(1)))

TARGETS     := $(foreach d,$(MAIN_DIRS),$(call name_of,$(d)))
TARGET_SRCS := $(foreach d,$(MAIN_DIRS),$(call srcs_in,$(d)))
SHARED_SRCS := $(filter-out $(TARGET_SRCS),$(ALL_SRCS))

src_to_obj   = $(patsubst $(SRC_DIR)/%.cc,$(OBJ_DIR)/%.o,$(1))
SHARED_OBJS := $(call src_to_obj,$(SHARED_SRCS))
BINS        := $(addprefix $(BIN_DIR)/,$(TARGETS))
DEPS        := $(patsubst %.o,%.d,$(call src_to_obj,$(ALL_SRCS)))

# ----------------------------------------------------------------- rules
MAKEFLAGS += --no-builtin-rules
.DELETE_ON_ERROR:
.PHONY: all clean list test $(TARGETS)

all: $(BINS)

# Short aliases: `make tools/foo` -> build/<mode>/bin/tools/foo
$(TARGETS): %: $(BIN_DIR)/%

# One link rule per discovered target: $(1) = main directory
define link_rule
$(BIN_DIR)/$(call name_of,$(1)): $(call src_to_obj,$(call srcs_in,$(1))) $(SHARED_OBJS)
	@mkdir -p $$(@D)
	$$(CXX) $$(LDFLAGS) $$^ $$(LDLIBS) -o $$@
endef
$(foreach d,$(MAIN_DIRS),$(eval $(call link_rule,$(d))))

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.cc
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

list:
	@printf '%s\n' $(TARGETS)

# `make test`: build and run every test program (src/tests/<area>/main.cc),
# continuing past failures; fails if any program failed.
TEST_BINS := $(sort $(filter $(BIN_DIR)/tests/%,$(BINS)))
test: $(TEST_BINS)
	@failed=0; for binary in $^; do $$binary || failed=1; done; \
	if [ $$failed -eq 0 ]; then echo "All test programs passed."; \
	else echo "Some test programs FAILED."; exit 1; fi

clean:
	$(RM) -r build

-include $(DEPS)