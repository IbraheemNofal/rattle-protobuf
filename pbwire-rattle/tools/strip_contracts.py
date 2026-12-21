#!/usr/bin/env python3
"""Turns Rattle source into plain Rust by dropping contracts and ghost code.

Used only to test the decoder's *logic* with rustc before the Rattle compiler is available.
It does not check, and says nothing about, the proofs. Usage: strip_contracts.py in.rt > out.rs
"""
import re, sys

out, lines, i = [], open(sys.argv[1]).read().split("\n"), 0
in_header = False
while i < len(lines):
    line = lines[i]
    s = line.strip()
    if s.startswith("#![") or s.startswith("ghost "):
        i += 1
        continue
    if re.match(r"\s*(pub\s+)?fn\s", line) and not s.endswith("{"):
        out.append(line)
        i += 1
        depth = 0
        # Skip requires/ensures blocks until the body's opening brace at depth 0.
        while i < len(lines):
            t = lines[i].strip()
            if depth == 0 and t == "{":
                out.append(lines[i])
                break
            depth += t.count("{") - t.count("}")
            i += 1
        i += 1
        continue
    out.append(line)
    i += 1
print("\n".join(out))
