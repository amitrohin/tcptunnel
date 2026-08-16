#
# https://make.mad-scientist.net/papers/advanced-auto-dependency-generation/#combine
#
# DEPDIR = ...
#     This implementation places dependency files into a subdirectory named .deps.
#
# DEPFLAGS = ...
#     These are the special GCC-specific flags which convince the compiler to generate the 
#     dependency file. Full descriptions can be found in the GCC manual section 
#     Options Controlling the Preprocessor:
#
#     -MT $@
#         Set the name of the target in the generated dependency file.
#     -MMD
#         Generate dependency information as a side-effect of compilation, not instead of 
#	  compilation. This version omits system headers from the generated dependencies: if you 
#	  prefer to preserve system headers as prerequisites, use -MD.
#     -MP
#         Adds a target for each prerequisite in the list, to avoid errors when deleting files.
#     -MF $(DEPDIR)/$*.d
#         Write the generated dependency file $(DEPDIR)/$*.d.
#
# %.o : %.c
#     Delete the built-in rules for building object files from .c files, so that our rule is 
#     used instead.
# ... $(DEPDIR)/%.d
#     Declare the generated dependency file as a prerequisite of the target, so that if it’s 
#     missing the target will be rebuilt.
# ... | $(DEPDIR)
#     Declare the dependency directory as an order-only prerequisite of the target, so that 
#     it will be created when needed.
#
# $(DEPDIR): ; @mkdir -p $@
#     Declare a rule for creating the dependency directory if it doesn’t exist.
#
# DEPFILES := ...
#     Generate a list of all the dependency files that could exist.
#
# $(DEPFILES):
#     Mention each dependency file as a target, so that make won’t fail if the file doesn’t exist.
#
# include ...
#     Include the dependency files that exist. Use wildcard to avoid failing on non-existent files.
#
# DEPDIR := .deps
# DEPFLAGS = -MT $@ -MMD -MP -MF $(DEPDIR)/$*.d
# 
# COMPILE.c = $(CC) $(DEPFLAGS) $(CFLAGS) $(CPPFLAGS) $(TARGET_ARCH) -c
# 
# %.o : %.c
# %.o : %.c $(DEPDIR)/%.d | $(DEPDIR)
#         $(COMPILE.c) $(OUTPUT_OPTION) $<
# 
# $(DEPDIR): ; @mkdir -p $@
# 
# DEPFILES := $(SRCS:%.c=$(DEPDIR)/%.d)
# $(DEPFILES):
# include $(wildcard $(DEPFILES))

.SUFFIXES:

OSNAME := $(shell uname -s | tr '[:upper:]' '[:lower:]')

PROG := tcptunnel
SRCS := foo.c io.c tuntap.c exit_ev.c ios_thread.c
ifeq ($(OSNAME),linux)
    SRCS += tuntap_linux.c
else ifeq ($(OSNAME),freebsd)
    SRCS += tuntap_freebsd.c
else
    $(error Unsupported OS: $(OSNAME))
endif
SRCS += main.c

CFLAGS := -g -march=native -O0 -pipe
CFLAGS += -Wall
#CFLAGS += -Wextra
#CFLAGS += -Werror
CFLAGS += -fvisibility=hidden

LDLIBS = -lpthread

PREFIX := /usr/local
BINDIR ?= $(PREFIX)/bin
OBJS := $(SRCS:%.c=%.o)
DEPS := $(SRCS:%.c=%.d)

uid := $(shell id -u)
sudo := $(if $(filter-out 0,$(uid)),sudo)

.PHONY: all
all: $(PROG)

$(PROG): $(OBJS)
	$(CC) $(LDFLAGS) $^ $(LDLIBS) -o $@
%.o: %.c 
	$(CC) -c $(CFLAGS) $(CPPFLAGS) -MT $@ -MMD -MP -MF $*.d $< -o $@

-include $(DEPS)
$(DEPS):;

.PHONY: install clean
install: $(PROG) | $(BINDIR)
	$(sudo) install -m 755 $(PROG) $(BINDIR)
$(BINDIR):; $(sudo) mkdir -p $@

clean:
	@-for f in $(OBJS) $(DEPS) $(PROG) *~; do rm -vf $$f; done
