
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
    Simulator(); 

    //上电，加载内核程序
    void bootWithKernel(std::istream &kernel_in);

    //加载用户程序
    void loadUserProgram(std::istream &user_in);

    //执行一条指令，如果有异常就去处理
    int decode_execute();  

    //执行全部指令，记录日志，只会自然死亡。
    void run();  

private:
    /* ===================== 常量与枚举 ===================== */

    static constexpr int REG_COUNT = 15;
    static constexpr int CC_COUNT  = 3;
    static constexpr int REG_NONE  = 0xF;  
    static constexpr int RSP       = 4;    

    /* ---- 条件码标志位索引 ---- */
    enum {
        ZF = 0,
        SF = 1,
        OF = 2
    };

    /* ---- 最终状态码（终止原因） ----*/
    enum {
        AOK = 1, 
        HLT = 2,  
        ADR = 3,  // 地址错误导致的终止
        INS = 4   // 非法指令导致的终止
    };

    /* ---- 异常码 ----*/
    enum {
        EXC_NONE  = 0,  
        EXC_ADR   = 1,  // 地址异常（越界 / 用户访问 kernel 区 / 无效地址），直接halt
        EXC_INS   = 2,  // 非法指令（非法 icode/ifun / 用户执行特权指令），直接halt
        EXC_ARITH = 3,  // 算术异常（如溢出）
        EXC_SYS_MOVREG = 4, 
        EXC_SYSRET =5,
        EXC_INTR  = 6 
    };

    /* ---- 指令编码 ----*/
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
        SYS    = 0xC,  
        IRET   = 0xD   
    };

    /* ---- 载入内存模式 ---- */
    enum class LoadRegion {                                  
        Any,          // 不限制
        KernelOnly,   // 只允许写入 [KERN_MEM_BASE, USER_MEM_BASE) 
        UserOnly      // 只允许写入 [USER_MEM_BASE, +∞) 
    };

    /* ---- 处理器模式 ---- */
    //权限包括：访问地址+特殊指令iret
    enum {
        MODE_KERNEL = 0,  
        MODE_USER   = 1  
    };

    // 当前已译码的指令
    DecodedInstruction current_inst;

    // 已加载程序的地址范围
    int min_address = -1;
    int max_address = -1;

    /* ---- 内存布局常量----
     *仍然使用同一个 mem（std::map<int,uint8_t>），
     * 通过地址区间和当前 mode 判断访问合法性。
     */
    // 内核内存区间：包含内核代码:异常向量表、handler、内核栈
    static constexpr int KERN_MEM_BASE  = 0x0000;  // 内核内存起始地址
    static constexpr int KERN_MEM_LIMIT = 0x2000;  // 内核内存结束地址（开区间）
    //      异常向量表基地址
    static constexpr int KERN_VEC_BASE  = 0x0100;  // 向量表起始地址，每个表项 8 字节：handler 地址
    //      内核栈默认栈顶
    static constexpr int KERN_STACK_TOP = 0x1FFF;  // 内核栈初始栈顶地址（向下生长）

    // 用户内存区间：用户程序代码:text+data
    static constexpr int USER_MEM_BASE  = 0x2000;  // 用户内存起始地址
    static constexpr int USER_MEM_LIMIT = 0x8000;  // 用户内存结束地址（可按需要调整，相当于是硬件内存的大小）

    static constexpr int KERN_ENTRY = 0x2000;


    /* ===================== 处理器状态 ===================== */

    int pc = 0;      // 程序计数器：在当前模式下的地址（Kernel/User 地址）
    int stat;        // 当前状态码（AOK/HLT/...）
    int cc[CC_COUNT];          // 条件码 ZF/SF/OF
    long long regs[REG_COUNT]; // 通用寄存器 rax..r14

    std::map<int, std::uint8_t> mem;  // 物理内存：统一视为 [0, +∞) 的字节映射

    /* ===================== Cache 相关 ===================== */
    bool cache_enabled = true;

    static constexpr int CACHE_BLOCK_SIZE = 8; 
    static constexpr int CACHE_NUM_SETS   = 16; 
    static constexpr int CACHE_WAYS       = 2;

    struct CacheLine {
        bool valid;                             
        unsigned long long tag;                
        bool dirty; 
        std::uint8_t data[CACHE_BLOCK_SIZE];    
    };

    CacheLine cache[CACHE_NUM_SETS][CACHE_WAYS];           
    int cache_lru[CACHE_NUM_SETS];             

    long long cache_read_hits  = 0;
    long long cache_read_miss  = 0;
    long long cache_write_hits = 0;
    long long cache_write_miss = 0;
    long long cache_write_backs  = 0;                     

    /* ===================== 模式与异常 ===================== */
    int mode;        
    int pending_exc;  // 捕获到但尚未处理的异常码


    /* ===================== 内部辅助函数声明 ===================== */

    //加载内核内存
    void loadYoToMem(std::istream &in, LoadRegion region); 

    //读取一个byte，对读内存失败进行挂起
    bool readByte(int addr, std::uint8_t &out);  

    //读字节
    bool readWord(int addr, long long &out);     

    //检查权限后写入byte
    void writeByte(int addr, std::uint8_t val);  

    //写入word
    void writeWord(int addr, long long val);     

    //取值->解析指令，异常挂起
    bool fetch(DecodedInstruction &inst);       

    //json导出，输入开关的含义是在最后halt的时候输出程序的全部mem，包括0部分。
    json dumpState(bool includeMem = false) const;

    //异常部分函数
    //挂起异常
    void raiseException(int exc);      

    //处理异常，从exc-code查idt，跳到handler
    void handleException(int exc, int fault_pc); 

    //判断地址是否属于内核地址空间。
    bool isKernelAddress(int addr) const;      

    //检查地址访问合法性：地址本身是否合法+与mode是否匹配
    bool canAccessAddress(int addr) const;    

    //pop上下文，用于iret
    bool popTrapFrame();                                                 

    //当前是否在内核态。
    bool inKernelMode() const { return mode == MODE_KERNEL; } 

    //当前是否在用户态。
    bool inUserMode() const { return mode == MODE_USER; }    

    //cache部分函数
    //cache初始化清空
    void resetCache();  
    
    //dirty时写回
    void writeBackLine(int index, int way);

    //写回旧行，装入新块。                       
    void loadBlockIntoLine(int index, int way,unsigned long long tag,int block_addr);             
    
    //结束统一写回。
    void flushCacheToMem();                  
};

#endif // Y86_CPU_H
