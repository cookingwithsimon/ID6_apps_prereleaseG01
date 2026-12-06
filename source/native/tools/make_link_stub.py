"""Build a link-only shared library that names functions the bmw-tools import lists omit.

The head-unit binary records the SONAME, so the car's own library resolves the calls. The udf
bodies are never copied onto the car and never executed.
"""
import re
import subprocess
import sys


def main():
    if len(sys.argv) < 6:
        sys.exit("usage: make_link_stub.py CLANG LD SONAME output.so FUNCTION...")
    clang, ld, soname, output = sys.argv[1:5]
    lines = ["/* generated link stub, not a car payload */", ".text"]
    for name in sys.argv[5:]:
        if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", name):
            sys.exit("not a function name: %s" % name)
        lines += [".global %s" % name, ".type %s, %%function" % name, "%s:" % name,
                  "    udf #0", ".size %s, .-%s" % (name, name)]
    assembly, obj = output + ".s", output + ".o"
    open(assembly, "w").write("\n".join(lines) + "\n")
    subprocess.check_call([clang, "--target=armv7-none-eabi", "-march=armv7-a", "-c", assembly, "-o", obj])
    subprocess.check_call([ld, "-shared", "-m", "armelf", "--soname=" + soname, obj, "-o", output])


if __name__ == "__main__":
    main()
