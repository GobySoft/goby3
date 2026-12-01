#!/usr/bin/env python3
"""Checks that the Julia and Python generators agree on the interface.yml format.

The two generators are separate implementations in separate languages, so nothing but a test
stops the shared format from drifting into two dialects. This runs both over the shared
conformance corpus and fails if they disagree about any file.

All the Julia checks run in one Julia process: starting Julia and loading the generator's
packages takes seconds, while checking a file takes milliseconds. Each file is still checked on
its own, in its own try block, so one file's error cannot hide another's.
"""

import argparse
import os
import subprocess
import sys
import tempfile

from goby import gen

# Reports one line per file: CONFORMANCE <index> accept, or CONFORMANCE <index> reject <message>,
# tab-separated, with the message on one line. The prefix keeps the generator's own output, if it
# ever prints any, from being taken for a result.
JULIA_DRIVER = r"""
include(ARGS[1])
for (index, interface) in enumerate(ARGS[2:end])
    try
        mktempdir() do dir
            goby_gen_cpp(interface, joinpath(dir, "out.cpp"), [])
        end
        println("CONFORMANCE\t$(index)\taccept")
    catch e
        println("CONFORMANCE\t$(index)\treject\t", replace(sprint(print, e), r"\s+" => " "))
    end
end
"""


def julia_results(julia, goby_jl, interfaces):
    """Returns {interface: (accepted, message)} from the Julia generator.

    accepted is None for a file Julia never reported on, which happens only when the Julia
    process itself fails (for example, gen_goby.jl does not load).
    """
    with tempfile.NamedTemporaryFile("w", suffix=".jl", delete=False) as handle:
        handle.write(JULIA_DRIVER)
        script = handle.name
    try:
        result = subprocess.run(
            [julia, f"--project={goby_jl}", script, os.path.join(goby_jl, "src", "gen_goby.jl")]
            + interfaces,
            capture_output=True,
            text=True,
        )
    finally:
        os.unlink(script)

    results = {}
    for line in result.stdout.splitlines():
        fields = line.split("\t", 3)
        if len(fields) < 3 or fields[0] != "CONFORMANCE":
            continue
        interface = interfaces[int(fields[1]) - 1]
        results[interface] = (fields[2] == "accept", fields[3] if len(fields) > 3 else "")

    if len(results) < len(interfaces):
        output = (result.stderr or result.stdout).strip()
        message = output or f"julia exited with status {result.returncode}"
        for interface in interfaces:
            results.setdefault(interface, (None, message))

    return results


def python_accepts(interface):
    try:
        gen.load(interface)
        return True, ""
    except gen.InterfaceError as error:
        return False, str(error)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--julia", required=True, help="path to the julia executable")
    parser.add_argument("--goby-jl", required=True, help="path to the Goby.jl package")
    parser.add_argument("--corpus", required=True, help="path to the conformance corpus")
    args = parser.parse_args(argv)

    cases = []
    for expected_accept, subdirectory in (
        (True, "valid"),
        (False, "invalid"),
        (False, "invalid-semantic"),
    ):
        directory = os.path.join(args.corpus, subdirectory)
        for name in sorted(os.listdir(directory)):
            cases.append((expected_accept, f"{subdirectory}/{name}", os.path.join(directory, name)))

    julia = julia_results(args.julia, args.goby_jl, [interface for _, _, interface in cases])

    failures = []
    for expected_accept, label, interface in cases:
        python_ok, python_message = python_accepts(interface)
        julia_ok, julia_message = julia[interface]

        for language, accepted, message in (
            ("python", python_ok, python_message),
            ("julia", julia_ok, julia_message),
        ):
            if accepted is None:
                failures.append(f"{label}: the {language} generator did not check it: {message}")
            elif accepted != expected_accept:
                verb = "rejected" if expected_accept else "accepted"
                failures.append(
                    f"{label}: the {language} generator {verb} it"
                    + (f": {message}" if message else "")
                )

        status = "accept" if expected_accept else "reject"
        print(f"{label}: both generators {status} (as expected)")

    if failures:
        print("\nThe generators disagree with the shared format:", file=sys.stderr)
        for failure in failures:
            print(f"  {failure}", file=sys.stderr)
        return 1

    return 0


if __name__ == "__main__":
    sys.exit(main())
