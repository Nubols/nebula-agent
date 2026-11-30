# Conversation screen benchmark

Run `make profile-conversation-screen` from the checkout root. The fixture
compares normal and persistent conversation screens across three interleaved
runs, using saved history and an offline 400-line response. It checks idle
scrolling, multiline resize, menus and disabling the mode, then reports idle
and post-workload runtime RSS. No model credentials or paid requests are used.

This is a bounded comparison, not proof of zero leakage or a universal memory
budget. Keep the same compiler, binary, terminal dimensions and workload when
comparing changes. See [terminal regressions](../../tests/docs/terminal.md) and
[profiling](../README.md) for broader measurement procedures.
