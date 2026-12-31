"""Keep LLVM's scheduled MIPS-I branches safe for the R3000A load delay."""
import re
import sys
from pathlib import Path

BRANCHES = set("b beq beqz bne bnez bgez bgtz blez bltz j jal jalr jr bal bgezal bltzal".split())
LOADS = set("lb lbu lh lhu lw lwl lwr mfc0 mfc2 cfc2".split())


def guard(source):
    lines = source.splitlines(keepends=True)
    targets = set()
    fallthroughs = set()
    pending = None
    labels = {}
    for i, line in enumerate(lines):
        code = line.partition("#")[0].strip()
        if not code:
            continue
        if code.endswith(":"):
            labels[code[:-1]] = i
            continue
        if code.startswith("."):
            continue
        op, *args = code.split()
        if pending and op in LOADS:
            branch, target = pending
            if branch in ("jr", "jalr") or not re.fullmatch(r"\$BB\d+_\d+", target):
                raise ValueError("load delay at indirect or external branch")
            targets.add(target)
            if branch not in ("b", "j"):
                fallthroughs.add(i)
        pending = (op, args[-1]) if op in BRANCHES else None

    # Every incoming edge to an affected label now has one independent cycle.
    insert_after = fallthroughs | {labels[target] for target in targets}
    return "".join(line + ("\tnop\n" if i in insert_after else "") for i, line in enumerate(lines))


if __name__ == "__main__":
    try:
        Path(sys.argv[2]).write_text(guard(Path(sys.argv[1]).read_text()))
    except (KeyError, ValueError) as error:
        sys.exit(f"Using conservative branch scheduling ({error})")
