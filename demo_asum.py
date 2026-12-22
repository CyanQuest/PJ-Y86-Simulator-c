"""运行本地模拟器，将 asum.yo 的每步 JSON 状态整理成便于投影的表格。"""

import argparse
import json
from pathlib import Path
import subprocess


ROOT = Path(__file__).resolve().parent
PROGRAM = ROOT / "test" / "asum.yo"


def read_instructions():
    # .yo 右栏有汇编文本。去掉注释、标签和 .quad 等数据声明。
    instructions = {}
    for line in PROGRAM.read_text(encoding="utf-8").splitlines():
        raw, _, source = line.partition("|")
        address, _, code = raw.partition(":")
        asm = source.split("#", 1)[0].split(":")[-1].strip()
        if code.strip() and asm and not asm.startswith("."):
            instructions[int(address, 16)] = " ".join(asm.split())
    return instructions


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--all", action="store_true", help="显示全部指令，默认只看控制流")
    args = parser.parse_args()
    instructions = read_instructions()
    try:
        with PROGRAM.open("rb") as source:
            trace = json.loads(subprocess.check_output([str(ROOT / "cpu")], stdin=source))
    except FileNotFoundError as exc:
        raise SystemExit(f"请检查文件 {exc.filename} 是否存在，并先运行 make。") from exc

    print(" #   PC     instruction          next   %rsp   %rsi  ZF            %rax")
    # 每条快照里的 PC 是执行后的地址，上一条快照给出本条指令的地址。
    pc = 0
    for step, state in enumerate(trace, 1):
        asm = instructions.get(pc, "?")
        reg = state["REG"]
        if args.all or asm.startswith(("call", "j", "ret", "halt")) or state["STAT"] != 1:
            print(f"{step:2}  {pc:#05x}  {asm:20} {state['PC']:#05x}  {reg['rsp']:#05x}"
                  f"  {reg['rsi']:4}   {state['CC']['ZF']}  {reg['rax']:#14x}")
        pc = state["PC"]
    print(f"共 {len(trace)} 步，STAT = {trace[-1]['STAT']}，%rax = {trace[-1]['REG']['rax']}")


if __name__ == "__main__":
    main()
