#!/bin/bash
# Build and run one test suite, with a JUnit report.
#
#   scripts/run-test.sh NAME SOURCE...
#
# NAME is both the test file stem (tests/test-NAME.c) and the report name
# (test-results/NAME.xml). Every extra argument is compiled alongside it, so a
# suite can pull in as much or as little of the tree as it actually needs -
# which is why the optics tests link the renderer and the calculator tests link
# nothing but the engine.
#
# JUnit output matters here for a specific reason: the console output of a test
# run scrolls past, and "it passed" then rests on someone's memory of a green
# line. A machine-readable report per check makes that verifiable after the
# fact, in CI and out of it.
set -euo pipefail
cd "$(dirname "$0")/.."

name="${1:?usage: run-test.sh NAME SOURCE...}"
shift

mkdir -p build/tests test-results

# Fonts and X are linked unconditionally: the drawing-dependent suites need
# them and a suite that does not simply never calls into them. Keeping one
# command line means a new suite never fails to build for a missing -lz.
gcc -O2 -Wall -Wextra -Wno-unused-parameter -Inative \
    -o "build/tests/test-$name" \
    "tests/test-$name.c" "$@" \
    $(pkg-config --cflags --libs xft x11 fontconfig freetype2) -lz -lm

out="/tmp/test-$name.out"
set +e
"./build/tests/test-$name" >"$out" 2>&1
rc=$?
set -e
cat "$out"

python3 - "$name" "$rc" "$out" <<'PY'
import sys, xml.etree.ElementTree as ET

name, rc, path = sys.argv[1], int(sys.argv[2]), sys.argv[3]
suite = ET.Element("testsuite", name=name)
cases = failures = 0
for line in open(path):
    s = line.strip()
    if s.startswith("ok   "):
        cases += 1
        ET.SubElement(suite, "testcase", classname=name, name=s[5:])
    elif s.startswith("FAIL "):
        cases += 1
        failures += 1
        case = ET.SubElement(suite, "testcase", classname=name, name=s[5:])
        ET.SubElement(case, "failure", message="check failed")
suite.set("tests", str(cases))
suite.set("failures", str(failures))
suite.set("errors", "0")
ET.ElementTree(suite).write(f"test-results/{name}.xml")
print(f"\njunit report: test-results/{name}.xml ({cases} cases, {failures} failures)")
PY

exit "$rc"
