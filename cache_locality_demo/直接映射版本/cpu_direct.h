
#ifndef Y86_CPU_H
#define Y86_CPU_H

#include <fstream>   
#include <map>
#include <cstdint>
#include <iostream>
#include <vector>
#include <string>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

/**
 * 指令译码结果结构体（保持不变）
 */
struct DecodedInstruction {
    int icode;
    int ifun;
    int rA;
    int rB;
    long long valC;
    int valP;
};

class Simulator
{
public:
    Simulator();  // ⭐ 需要在实现中补充：初始化 mode / pending_exc / 内核相关常量等

        // 上电 + 烧内核镜像（清空整个机器，只加载 kernel.yo）
    void bootWithKernel(std::istream &kernel_in);

    // 在已有内核基础上加载用户程序（只写用户区，不动内核区 & 不重置 CPU 状态）
    void loadUserProgram(std::istream &user_in);

    /**
     * 执行一条指令（包含取指 / 译码 / 执行 / 异常检查）。
     * - Layer0: 在每条指令末尾统一检查 pending_exc 并调用 handleException。
     * - Layer1: 处理 SYS / IRET 指令的执行语义（仅声明，具体逻辑在 cpp）。
     */
    int decode_execute();  // ⭐ 实现中需要重构：加入 pending_exc 处理、调用 handleException、支持 SYS/IRET、新的异常流程

    /**
     * 主运行循环：
     * - 每次调用 decode_execute() 并记录日志。
     * - 当 stat != AOK 时退出循环。
     * - 注意：ADR / INS 不再直接由硬件设置为 stat，而是由内核/程序决定终止状态。
     */
    void run();  // ⭐ 实现中保持循环结构，但语义变为“只由 stat 控制是否终止”，异常通过 handler 而不是直接终止

private:
    /* ===================== 常量与枚举 ===================== */

    static constexpr int REG_COUNT = 15;
    static constexpr int CC_COUNT  = 3;
    static constexpr int REG_NONE  = 0xF;  // 无效寄存器编码，用在某些指令中
    static constexpr int RSP       = 4;    // 栈指针寄存器索引（同时用于内核栈 / 用户栈）

    /* ---- 条件码标志位索引 ---- */
    enum {
        ZF = 0,
        SF = 1,
        OF = 2
    };

    /* ---- 状态码（终止原因） ----
     * 注意：异常不再直接把 stat 设为 ADR/INS；
     * stat 主要用于“最终终止状态”（HALT 或内核决定的错误码）。
     */
    enum {
        AOK = 1,  // 正常运行
        HLT = 2,  // HALT 指令导致的停止
        ADR = 3,  // 地址错误导致的终止（由内核/handler 最终设置）
        INS = 4   // 非法指令导致的终止（由内核/handler 最终设置）
    };

    /* ---- 处理器模式 ---- */
    enum {
        MODE_KERNEL = 0,  // 内核态：可以访问整个地址空间，执行特权指令
        MODE_USER   = 1   // 用户态：不能访问 kernel 区，不能执行特权指令（如 IRET）
    };

    /* ---- 异常码（exception code） ----
     * 用于异常控制流（ECF）和异常向量表索引。
     */
    enum {
        EXC_NONE  = 0,  // 无异常
        EXC_ADR   = 1,  // 地址异常（越界 / 用户访问 kernel 区 / 无效地址）
        EXC_INS   = 2,  // 非法指令（非法 icode/ifun / 用户执行特权指令）
        EXC_ARITH = 3,  // 算术异常（如溢出等，目前可选使用）
        EXC_SYS_MOVREG   = 4,   // 系统调用（SYS 指令触发）
        EXC_SYSRET =5,
        EXC_INTR  = 6  // 外部中断/软件中断（你这层想支持的中断）
        // 预留：EXC_TIMER = 7, ... 用于后续 Layer2 并发
    };

    /* ---- 指令编码 ----
     * 在原有基础上增加 SYS / IRET。
     */
    enum {
        HALT   = 0x0,
        NOP    = 0x1,
        RRMOVQ = 0x2,
        IRMOVQ = 0x3,
        RMMOVQ = 0x4,
        MRMOVQ = 0x5,
        OPQ    = 0x6,
        JXX    = 0x7,
        CALL   = 0x8,
        RET    = 0x9,
        PUSHQ  = 0xA,
        POPQ   = 0xB,
        SYS    = 0xC,  // ⭐ 新增：系统调用指令，触发 EXC_SYS，进入内核 syscall handler
        IRET   = 0xD   // ⭐ 新增：中断/异常返回指令，仅在内核态允许，用于从内核返回用户态
    };

    enum class LoadRegion {                                      // NEW
        Any,          // 不限制（一般不用）                      // NEW
        KernelOnly,   // 只允许写入 [KERN_MEM_BASE, USER_MEM_BASE)  // NEW
        UserOnly      // 只允许写入 [USER_MEM_BASE, +∞)          // NEW
    };   

    /* ---- 内存布局常量（“两级内存”划分） ----
     * 注意：仍然使用同一个 mem（std::map<int,uint8_t>），
     * 通过地址区间和当前 mode 判断访问合法性。
     */
    // ⭐ 内核内存区间：包含内核代码、数据、异常向量表、handler、内核栈等
    static constexpr int KERN_MEM_BASE  = 0x0000;  // 内核内存起始地址
    static constexpr int KERN_MEM_LIMIT = 0x2000;  // 内核内存结束地址（开区间）

    // ⭐ 用户内存区间：用户程序代码 / 数据 / 栈
    static constexpr int USER_MEM_BASE  = 0x2000;  // 用户内存起始地址
    static constexpr int USER_MEM_LIMIT = 0x8000;  // 用户内存结束地址（可按需要调整）

    // ⭐ 异常向量表基地址（位于内核区）
    static constexpr int KERN_VEC_BASE  = 0x0100;  // 向量表起始地址，每个表项 8 字节：handler 地址

    // ⭐ 内核栈默认栈顶（位于内核区）
    static constexpr int KERN_STACK_TOP = 0x1FFF;  // 内核栈初始栈顶地址（向下生长）

    static constexpr int KERN_ENTRY = 0x2000;


    /* ===================== 处理器状态 ===================== */

    int pc = 0;      // 程序计数器：在当前模式下的地址（Kernel/User 地址）
    int stat;        // 当前状态码（AOK/HLT/...）
    int cc[CC_COUNT];          // 条件码 ZF/SF/OF
    long long regs[REG_COUNT]; // 通用寄存器 rax..r14

    std::map<int, std::uint8_t> mem;  // 物理内存：统一视为 [0, +∞) 的字节映射

    /* ===================== Cache 相关 ===================== */

    static constexpr int CACHE_BLOCK_SIZE = 8;   // 每个 cache 行 8 字节（1 个 word）
    static constexpr int CACHE_NUM_SETS   = 16;  // 16 组，直接映射

    struct CacheLine {
        bool valid;                              // 行是否有效
        unsigned long long tag;                  // 块标记
        bool dirty; 
        std::uint8_t data[CACHE_BLOCK_SIZE];     // 行内数据
    };


    CacheLine cache[CACHE_NUM_SETS];             // 直接映射：每组 1 行

    bool cache_enabled = true;                   // 将来可关掉 cache 做对比

    long long cache_read_hits  = 0;
    long long cache_read_miss  = 0;
    long long cache_write_hits = 0;
    long long cache_write_miss = 0;
    long long cache_write_backs  = 0;

    void resetCache();                           // 初始化/清空 cache
    void writeBackLine(int index);                         // ★ 写回某一行（如果 dirty）
    void loadBlockIntoLine(int index,
                           unsigned long long tag,
                           int block_addr);                // ★ 写回旧行 + 装入新块
    void flushCacheToMem();                                // ★ 结束时统一写回

    /* ===================== 模式/异常 ===================== */
    int mode;         // ⭐ 当前处理器模式：MODE_KERNEL / MODE_USER
    int pending_exc;  // ⭐ 当前指令执行过程中捕获到但尚未处理的异常码（EXC_*）

    // 当前已译码的指令
    DecodedInstruction current_inst;

    // 已加载程序的地址范围（仍用于初始化 pc 等）
    int min_address = -1;
    int max_address = -1;

    /* ===================== 内部辅助函数声明 ===================== */

    void loadYoToMem(std::istream &in, LoadRegion region); 
    /**
     * 从指定地址读取一个字节。
     * - Layer0/1 改造点：
     *   1) 根据当前 mode 和地址区间调用 canAccessAddress 检查权限：
     *      - 用户态访问内核地址 -> raiseException(EXC_ADR)，返回 false。
     *   2) 对非法地址（例如负数）也调用 raiseException(EXC_ADR)。
     *   3) 读失败不再直接设置 stat，而是只通过 pending_exc 传递异常。
     */
    bool readByte(int addr, std::uint8_t &out);  // ⭐ 实现需要加入权限检查 + 使用 raiseException

    /**
     * 从指定地址读取一个 8 字节的“字”（小端）。
     * - 调用 readByte 逐字节读取；
     * - 如果任何一次 readByte 失败，则返回 false。
     * - 不直接修改 stat，异常通过 pending_exc 传递。
     */
    bool readWord(int addr, long long &out);     // ⭐ 实现需要改成依赖 readByte 的异常传播，不直接设置 stat

    /**
     * 向指定地址写入一个字节。
     * - 在写入前根据 canAccessAddress 检查权限；
     * - 用户态写内核区/非法地址 -> raiseException(EXC_ADR)，直接 return；
     * - 不直接修改 stat。
     */
    void writeByte(int addr, std::uint8_t val);  // ⭐ 实现需要加入权限检查 + 使用 raiseException

    /**
     * 向指定地址写入一个 8 字节“字”（小端）。
     * - 调用 writeByte 逐字节写入；
     * - 如果期间发生异常（pending_exc 被设置），则停止写入。
     */
    void writeWord(int addr, long long val);     // ⭐ 实现需要改成依赖 writeByte 的异常传播，不直接设置 stat

    /**
     * 取指并解析当前指令，填充 DecodedInstruction。
     * - 使用 readByte / readWord 读取 specifier / regByte / valC；
     * - 若 icode/ifun 非法 -> raiseException(EXC_INS) 并返回 false；
     * - 若内存访问失败 -> 返回 false（pending_exc 中已有异常码）。
     */
    bool fetch(DecodedInstruction &inst);        // ⭐ 实现需要支持 SYS/IRET，非法指令通过 raiseException(EXC_INS)

    /**
     * 抛出异常（只在当前指令内记录，不立即改变 stat）。
     * - 若当前 pending_exc == EXC_NONE，则设置为 exc；
     * - 若已有异常，则保留第一个（硬件一般只记第一个）。
     */
    void raiseException(int exc);                // ⭐ 新增：供各处调用统一设置 pending_exc

    /**
     * 处理异常：在指令末尾统一调用。
     * - 参数：
     *   exc      : 待处理的异常码（EXC_*）
     *   fault_pc : 发生异常的指令地址（一般是当前指令的起始 PC）
     *
     * 硬件动作：
     *   1) 切换到内核态：mode = MODE_KERNEL；
     *   2) 使用 regs[RSP] 作为内核栈指针，在内核栈上压入最小上下文：
     *      - fault_pc（出错时的 PC 或返回地址）
     *      - 旧的 stat / cc / mode 等（具体布局在实现中约定）；
     *   3) 从异常向量表 KERN_VEC_BASE + 8 * exc 中读取 handler 地址；
     *   4) 设置 pc = handler_addr，stat = AOK，pending_exc = EXC_NONE。
     */
    void handleException(int exc, int fault_pc); // ⭐ 新增：ECF 核心入口，由 decode_execute 尾部调用

    /**
     * 判断某个地址是否属于内核地址空间。
     * - 用于权限检查。
     */
    bool isKernelAddress(int addr) const;        // ⭐ 新增：根据 KERN_MEM_BASE/ KERN_MEM_LIMIT 判断

    /**
     * 判断当前 mode 下是否允许访问某个地址。
     * - 内核态：总是允许（只要地址合法）；
     * - 用户态：访问 isKernelAddress(addr) == true 时不允许。
     */
    bool canAccessAddress(int addr) const;       // ⭐ 新增：权限检查统一入口（read/write 使用）

    // 在类的 private 声明区中加：                                      // NEW（在 .h 里）
    bool popTrapFrame();                                                  // NEW: IRET 用来从内核栈恢复上下文


    /**
     * 当前是否在内核态。
     */
    bool inKernelMode() const { return mode == MODE_KERNEL; } // ⭐ 新增：小工具，便于实现中判断特权指令

    /**
     * 当前是否在用户态。
     */
    bool inUserMode() const { return mode == MODE_USER; }     // ⭐ 新增：小工具，便于实现中判断特权指令

    /**
     * 以 JSON 格式导出当前处理器状态（用于日志）。
     * - 需要补充输出：
     *   - MODE（"KERNEL"/"USER"）
     *   - pending_exc（可选，调试用）
     * - 其它部分（PC/STAT/CC/REG/MEM）保持原有逻辑。
     */

     json dumpState(bool includeMem = false) const;                // ⭐ 实现中加入 mode / pending_exc 的输出

};

#endif // Y86_CPU_H
