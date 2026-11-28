#!/bin/bash
# Build and run the system-information tests.
#
# Two groups: the parsers, driven with fixed buffers so the edge cases are
# genuinely exercised, and the live readers, asserting only the properties that
# must hold on any Linux box. The second group deliberately does not assert
# exact numbers - a test that only passes on the machine it was written on is
# not a test.
#
# This suite needs no X server: sysinfo.c reads the kernel and nothing else.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/tests test-results
gcc -O2 -Wall -Wextra -Wno-unused-parameter -Inative \
    -o build/tests/test-sysinfo \
    tests/test-sysinfo.c native/sysinfo.c -lm

# Write a JUnit report alongside the console output, so each check is visible
# rather than only a pass/fail summary.
set +e
./build/tests/test-sysinfo | tee /tmp/sysinfo.out
rc=${PIPESTATUS[0]}
set -e

python3 - "$rc" <<'PY'
import sys, xml.etree.ElementTree as ET

rc = int(sys.argv[1])
suite = ET.Element("testsuite", name="sysinfo")
cases = failures = 0
for line in open("/tmp/sysinfo.out"):
    s = line.strip()
    if s.startswith("ok   "):
        cases += 1
        ET.SubElement(suite, "testcase", classname="sysinfo", name=s[5:])
    elif s.startswith("FAIL "):
        cases += 1
        failures += 1
        case = ET.SubElement(suite, "testcase", classname="sysinfo", name=s[5:])
        ET.SubElement(case, "failure", message="check failed")
suite.set("tests", str(cases))
suite.set("failures", str(failures))
suite.set("errors", "0")
ET.ElementTree(suite).write("test-results/sysinfo.xml")
print(f"junit report: test-results/sysinfo.xml ({cases} cases, {failures} failures)")
PY

exit "$rc"
