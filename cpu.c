#include "cpu_common.h"

enum { ALU_ADD, ALU_SUB, ALU_AND, ALU_XOR };

static int valid_opcode(int icode, int ifun)
{
    switch (icode) {
    case I_RRMOVQ:  // 包括条件传送 cmovXX
    case I_JMP:
        return ifun <= 6;
    case I_ALU:
        return ifun <= ALU_XOR;
    case I_HALT:
    case I_NOP:
    case I_IRMOVQ:
    case I_RMMOVQ:
    case I_MRMOVQ:
    case I_CALL:
    case I_RET:
    case I_PUSHQ:
    case I_POPQ:
        return ifun == 0;
    default:
        return 0;
    }
}

static int valid_registers(const CPU *cpu)
{
    // 寄存器字节中没有用到的半字节必须是 F（RNONE）。
    switch (cpu->icode) {
    case I_IRMOVQ:
        return cpu->rA == RNONE && cpu->rB != RNONE;
    case I_PUSHQ:
    case I_POPQ:
        return cpu->rA != RNONE && cpu->rB == RNONE;
    default:
        return cpu->rA != RNONE && cpu->rB != RNONE;
    }
}

void fetch(CPU *cpu)
{
    uint64_t byte0 = read_mem(cpu, cpu->pc, 1);
    if (cpu->stat != AOK) return;
    cpu->icode = (int)(byte0 >> 4);
    cpu->ifun = (int)(byte0 & 0xF);

    if (!valid_opcode(cpu->icode, cpu->ifun)) {
        cpu->stat = INS;
        return;
    }
    if (cpu->icode == I_HALT) {
        cpu->stat = HLT;
        return;
    }

    // 用 valP 记录下一个待读的字节，读完后它就是顺序下一地址。
    cpu->valP = cpu->pc + 1;
    cpu->rA = cpu->rB = RNONE;
    cpu->valC = 0;
    int icode = cpu->icode;
    int has_registers = icode == I_RRMOVQ || icode == I_IRMOVQ ||
                        icode == I_RMMOVQ || icode == I_MRMOVQ ||
                        icode == I_ALU || icode == I_PUSHQ || icode == I_POPQ;
    int has_constant = icode == I_IRMOVQ || icode == I_RMMOVQ ||
                       icode == I_MRMOVQ || icode == I_JMP || icode == I_CALL;

    if (has_registers) {
        uint64_t reg_byte = read_mem(cpu, cpu->valP, 1);
        if (cpu->stat != AOK) return;
        cpu->rA = (int)(reg_byte >> 4);
        cpu->rB = (int)(reg_byte & 0xF);
        if (!valid_registers(cpu)) {
            cpu->stat = INS;
            return;
        }
        cpu->valP++;
    }
    if (has_constant) {
        cpu->valC = read_mem(cpu, cpu->valP, 8);
        if (cpu->stat != AOK) return;
        cpu->valP += 8;
    }
}

void decode(CPU *cpu)
{
    int srcA = RNONE;
    int srcB = RNONE;

    switch (cpu->icode) {
    case I_RRMOVQ:
        srcA = cpu->rA;
        break;
    case I_ALU:
    case I_RMMOVQ:
        srcA = cpu->rA;
        srcB = cpu->rB;
        break;
    case I_MRMOVQ:
        srcB = cpu->rB;
        break;
    case I_PUSHQ:
        srcA = cpu->rA;
        srcB = RSP;
        break;
    case I_CALL:
        srcB = RSP;
        break;
    case I_POPQ:
    case I_RET:
        srcA = srcB = RSP;
        break;
    }

    // 写回前先读出旧值，pushq %rsp 压入的也是旧栈顶地址。
    cpu->valA = srcA == RNONE ? 0 : cpu->reg[srcA];
    cpu->valB = srcB == RNONE ? 0 : cpu->reg[srcB];
}

static void execute_alu(CPU *cpu)
{
    // uint64_t 运算保留低 64 位，再根据符号位判断有符号溢出。
    switch (cpu->ifun) {
    case ALU_ADD:
        cpu->valE = cpu->valB + cpu->valA;
        break;
    case ALU_SUB:
        cpu->valE = cpu->valB - cpu->valA;
        break;
    case ALU_AND:
        cpu->valE = cpu->valB & cpu->valA;
        break;
    case ALU_XOR:
        cpu->valE = cpu->valB ^ cpu->valA;
        break;
    }

    cpu->zf = (cpu->valE == 0);
    cpu->sf = cpu->valE >> 63;
    int signA = cpu->valA >> 63;
    int signB = cpu->valB >> 63;
    int signE = cpu->sf;
    if (cpu->ifun == ALU_ADD) {
        cpu->of = (signA == signB) && (signE != signB);
    } else if (cpu->ifun == ALU_SUB) {
        cpu->of = (signA != signB) && (signE != signB);
    } else {
        cpu->of = 0;
    }
}

void execute(CPU *cpu)
{
    cpu->valE = 0;
    cpu->cnd = 0;
    switch (cpu->icode) {
    case I_IRMOVQ:
        cpu->valE = cpu->valC;
        break;
    case I_RRMOVQ:
        cpu->valE = cpu->valA;
        cpu->cnd = check_cond(cpu, cpu->ifun);
        break;
    case I_JMP:
        cpu->cnd = check_cond(cpu, cpu->ifun);
        break;
    case I_ALU:
        execute_alu(cpu);
        break;
    case I_RMMOVQ:
    case I_MRMOVQ:
        cpu->valE = cpu->valB + cpu->valC;
        break;
    case I_PUSHQ:
    case I_CALL:
        cpu->valE = cpu->valB - 8;
        break;
    case I_POPQ:
    case I_RET:
        cpu->valE = cpu->valB + 8;
        break;
    }
}

void memory_stage(CPU *cpu)
{
    cpu->valM = 0;
    switch (cpu->icode) {
    case I_RMMOVQ:
    case I_PUSHQ:
        write_mem(cpu, cpu->valE, 8, cpu->valA);
        break;
    case I_CALL:
        // 调用时保存返回地址，跳转目标由 update_pc 使用。
        write_mem(cpu, cpu->valE, 8, cpu->valP);
        break;
    case I_MRMOVQ:
        cpu->valM = read_mem(cpu, cpu->valE, 8);
        break;
    case I_POPQ:
    case I_RET:
        cpu->valM = read_mem(cpu, cpu->valA, 8);
        break;
    }
}

void write_back(CPU *cpu)
{
    int dstE = RNONE;
    int dstM = RNONE;
    switch (cpu->icode) {
    case I_RRMOVQ:
        if (cpu->cnd) dstE = cpu->rB;
        break;
    case I_IRMOVQ:
    case I_ALU:
        dstE = cpu->rB;
        break;
    case I_MRMOVQ:
        dstM = cpu->rA;
        break;
    case I_PUSHQ:
    case I_CALL:
    case I_RET:
        dstE = RSP;
        break;
    case I_POPQ:
        dstE = RSP;
        dstM = cpu->rA;
        break;
    }

    // popq %rsp 的两个目标都是 RSP，最后写入弹出的值。
    if (dstE != RNONE) cpu->reg[dstE] = cpu->valE;
    if (dstM != RNONE) cpu->reg[dstM] = cpu->valM;
}

void update_pc(CPU *cpu)
{
    if (cpu->icode == I_CALL || (cpu->icode == I_JMP && cpu->cnd)) {
        cpu->pc = cpu->valC;
    } else if (cpu->icode == I_RET) {
        cpu->pc = cpu->valM;
    } else {
        cpu->pc = cpu->valP;
    }
}
