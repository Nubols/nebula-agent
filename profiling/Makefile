# Convenience entry point; defaults to the small offline smoke suite.
.DEFAULT_GOAL := smoke
.SUFFIXES:
ROOT := $(abspath ..)
Makefile: ;
.PHONY: all smoke test clean
all: smoke
smoke:
	$(MAKE) -C "$(ROOT)" profile-smoke
test:
	$(MAKE) -C "$(ROOT)" profile-test
clean:
	$(MAKE) -C "$(ROOT)" profile-clean
%:
	$(MAKE) -C "$(ROOT)" $@
