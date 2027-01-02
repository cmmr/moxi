"""Runs the commands of docs/modelling-a-study.md.

    python c/cli/tests/check_docs.py MOXI

Each section of the document is run in the folder of the sections before it. An
input file that a `console` block shows, with `cat` or `expand`, is written
there, with tabs for the blanks that end at a tab stop, and the command must
print what is shown. The commands of the `sh` blocks are then run as they stand. Every line of the other `console`
blocks must be a line of what `moxi info` prints for a file that the section has
made, or of what a command of the section says with --verbose; `...` stands for
lines that are left out.
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__)))))


def unexpand(line, command, n_cells):
    """The line of a file that `cat` on a terminal, or this `expand`, shows. A
    blank in the last cell can end at a tab stop, too."""
    m = re.search(r"-t ([0-9,]+)", command)
    stops = [int(x) for x in m.group(1).split(",")] if m else [8]
    if len(stops) == 1:
        stops = range(stops[0], len(line) + 1, stops[0])
    out, at = "", 0
    for stop in stops:
        if stop <= len(line) and line[stop - 1] == " " and \
                out.count("\t") < n_cells - 1:
            out += line[at:stop].rstrip(" ") + "\t"
            at = stop
    return out + line[at:]


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    moxi = os.path.abspath(sys.argv[1])
    path = os.path.join(ROOT, "docs", "modelling-a-study.md")
    with open(path, encoding="utf-8") as f:
        text = f.read()
    bad, n_commands, n_lines = [], 0, 0
    with tempfile.TemporaryDirectory() as tmp:
        bin_ = os.path.join(tmp, "bin")
        os.mkdir(bin_)
        shutil.copy(moxi, bin_)
        env = {**os.environ, "PATH": bin_ + os.pathsep + os.environ["PATH"]}

        def run(command, *more):
            done = subprocess.run(["sh", "-ec", command, *more], cwd=tmp,
                                  env=env, capture_output=True)
            out = (done.stdout + done.stderr).decode("utf-8")
            if done.returncode:
                bad.append("%s\n%s" % (command, out))
            return out.splitlines()

        for section in re.split(r"(?m)^## ", text):
            title = section.split("\n", 1)[0]
            shown, commands = [], []
            for kind, body in re.findall(r"(?ms)^```(\w+)\n(.*?)^```$",
                                         section):
                if kind == "sh":
                    commands.append(body)
                m = re.match(r"\$ (?:cat|expand .*) (\S+)\n", body)
                if kind == "console" and m:
                    command, *rows = body.split("\n")[:-1]
                    n = unexpand(rows[0], command, 99).count("\t") + 1
                    with open(os.path.join(tmp, m.group(1)), "w",
                              encoding="utf-8", newline="\n") as f:
                        f.writelines(unexpand(x, command, n) + "\n"
                                     for x in rows)
                    got = run(command[2:] + (" | expand" if command.startswith(
                        "$ cat") else ""))
                    if got != rows:
                        bad.append("%s: '%s' prints something else" % (
                            title, command))
                elif kind == "console":
                    shown += body.splitlines()
            printed = set()
            for c in commands:
                for made in set(re.findall(r"moxi create (\S+)", c)):
                    if os.path.exists(os.path.join(tmp, made)):
                        os.remove(os.path.join(tmp, made))
                n_commands += len(re.findall(r"(?m)^moxi ", c))
                out = run(re.sub(r"(?m)^(moxi (?:create|add) \S+)",
                                 r"\1 --verbose", c))
                printed.update(out)
                for f in set(re.findall(r"moxi (?:create|add) (\S+)", c)):
                    printed.update(run("moxi validate " + f))
                    printed.update(run("moxi info " + f))
            for x in shown:
                n_lines += 1
                if x.strip(" \u2502") not in ("", "...") and x not in printed:
                    bad.append("%s: no command prints: %s" % (title, x))
    for x in bad:
        print("FAIL " + x)
    print("%s: %d commands, %d lines of output, %d failed" % (
        os.path.basename(path), n_commands, n_lines, len(bad)))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
