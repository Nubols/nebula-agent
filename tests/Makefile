# Convenience entry point; shares the root build graph and compiler flags.
.DEFAULT_GOAL := test
.SUFFIXES:
ROOT := $(abspath ..)
Makefile: ;
.PHONY: all test
all: test
test:
	$(MAKE) -C "$(ROOT)" test
%:
	$(MAKE) -C "$(ROOT)" $@
