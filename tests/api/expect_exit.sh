#!/usr/bin/env bash
# expect_exit.sh CODE COMMAND [ARGS...]: run COMMAND, pass if it exits with
# CODE. CTest only knows "zero or not"; abi_check.sh has three answers.
expected="$1"
shift
"$@"
rc=$?
if [ "$rc" -ne "$expected" ]; then
    echo "expect_exit: expected exit status $expected, got $rc" >&2
    exit 1
fi
exit 0
