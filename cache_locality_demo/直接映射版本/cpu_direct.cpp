#include "cpu_adv.h"

// =================== 构造函数 & 基本状态 ===================

// 初始化 pc/stat/cc/regs/min_address/max_address/mode/pending_exc
Simulator::Simulator()
    : pc(0),
      stat(AOK),
      mode(MODE_KERNEL),        // 初始在内核态
      pending_exc(EXC_NONE)     // 当前没有挂起异常
{
    // 初始化条件码
    cc[ZF] = 1;
    cc[SF] = 0;
    cc[OF] = 0;

    // 初始化通用寄存器
    for (int i = 0; i < REG_COUNT; ++i) {
        regs[i] = 0;
    }

    // 默认把 %rsp 指向内核栈顶，方便一上来就能处理异常
    regs[RSP] = KERN_STACK_TOP;

    // 清空内存映射
    mem.clear();

    // 初始化已加载程序的地址范围
    min_address = -1;
    max_address = -1;

    // 初始化 Cache
    resetCache();
}

/// cache
void Simulator::resetCache() {
    for (int i = 0; i < CACHE_NUM_SETS; ++i) {
        cache[i].valid = false;
        cache[i].dirty = false;
        cache[i].tag   = 0;
        for (int b = 0; b < CACHE_BLOCK_SIZE; ++b) {
            cache[i].data[b] = 0;
        }
    }

    cache_read_hits    = 0;
    cache_read_miss    = 0;
    cache_write_hits   = 0;
    cache_write_miss   = 0;
    cache_write_backs  = 0;
}

// 将某一组 index 的 cache 行（如果 valid+dirty）写回到 mem
void Simulator::writeBackLine(int index) {
    if (!cache_enabled) return;  // 关 cache 时不做多余事

    CacheLine &line = cache[index];
    if (!line.valid || !line.dirty) {
        return;
    }

    const int B = CACHE_BLOCK_SIZE;
    const int S = CACHE_NUM_SETS;

    // block_addr = tag * S + index
    int block_addr = static_cast<int>(line.tag) * S + index;
    int base_addr  = block_addr * B;

    for (int i = 0; i < B; ++i) {
        int addr = base_addr + i;
        mem[addr] = line.data[i];

        // 更新全局内存范围
        if (min_address == -1 || addr < min_address) min_address = addr;
        if (max_address == -1 || addr > max_address) max_address = addr;
    }

    line.dirty = false;
    cache_write_backs++;
}



// 在 index 处装入 (block_addr, tag) 对应的块，必要时写回旧块
void Simulator::loadBlockIntoLine(int index,
                                  unsigned long long tag,
                                  int block_addr) {
    // 先把旧的（valid+dirty）写回主存
    writeBackLine(index);

    const int B = CACHE_BLOCK_SIZE;
    int base_addr = block_addr * B;
    CacheLine &line = cache[index];

    // 从主存装 B 个字节（未写过的地址视为 0）
    for (int i = 0; i < B; ++i) {
        int addr = base_addr + i;
        auto it = mem.find(addr);
        if (it == mem.end()) {
            line.data[i] = 0;
        } else {
            line.data[i] = it->second;
        }
    }

    line.valid = true;
    line.dirty = false;    // 新装入的块尚未被修改
    line.tag   = tag;
}

// 将 cache 中所有 dirty 行写回主存（用于 run() 结束前）
void Simulator::flushCacheToMem() {
    if (!cache_enabled) return;

    const int S = CACHE_NUM_SETS;
    for (int index = 0; index < S; ++index) {
        writeBackLine(index);
    }
}


// =================== 异常标记 ===================

void Simulator::raiseException(int exc)
{
    if (exc == EXC_NONE) return;          // 无异常就忽略

    // 只记录第一条异常：后续异常不覆盖
    if (pending_exc == EXC_NONE) {
        pending_exc = exc;
    }
}

// =================== 地址权限 & 内存访问 ===================

// 判断地址是否在内核地址空间内
bool Simulator::isKernelAddress(int addr) const {
    if (addr < 0) return false;
    return (addr >= KERN_MEM_BASE && addr < KERN_MEM_LIMIT);
}

// 根据当前 mode 判断是否允许访问某个物理地址
bool Simulator::canAccessAddress(int addr) const {
    if (addr < 0) {
        return false;
    }

    if (inKernelMode()) {
        // 内核态：可以访问整个非负物理地址空间
        return true;
    } else {
        // 用户态：禁止访问内核区，并限制在用户区范围内
        if (isKernelAddress(addr)) {
            return false;
        }
        if (addr >= USER_MEM_BASE && addr < USER_MEM_LIMIT) {
            return true;
        }
        return false;
    }
}

// 按地址读取一个字节（带权限检查 & 异常）
bool Simulator::readByte(int addr, std::uint8_t &out)
{
    // 1) 权限检查：非法地址 / 用户态访问内核区 -> ADR
    if (!canAccessAddress(addr)) {
        raiseException(EXC_ADR);
        return false;
    }

    // 2) 如未启用 cache，直接访问主存：未写过 => 0
    if (!cache_enabled) {
        auto it = mem.find(addr);
        out = (it == mem.end()) ? 0 : it->second;
        return true;
    }

    const int B = CACHE_BLOCK_SIZE;
    const int S = CACHE_NUM_SETS;

    int block_addr = addr / B;
    int index      = block_addr % S;
    unsigned long long tag =
        static_cast<unsigned long long>(block_addr / S);
    int offset     = addr % B;

    CacheLine &line = cache[index];

    // 3) hit：直接从 cache 行读取
    if (line.valid && line.tag == tag) {
        cache_read_hits++;
        out = line.data[offset];
        return true;
    }

    // 4) miss：必要时写回旧块，再装入新块
    cache_read_miss++;
    loadBlockIntoLine(index, tag, block_addr);

    out = cache[index].data[offset];
    return true;
}

// 按地址写一个字节（带权限检查 & 异常）
// 写策略：write-back + write-allocate
void Simulator::writeByte(int addr, std::uint8_t val)
{
    // 1) 权限检查
    if (!canAccessAddress(addr)) {
        raiseException(EXC_ADR);
        return;
    }

    // 2) 关闭 cache 时的退化路径：直接写主存（行为与之前一致）
    if (!cache_enabled) {
        mem[addr] = val;
        if (min_address == -1 || addr < min_address) min_address = addr;
        if (max_address == -1 || addr > max_address) max_address = addr;
        return;
    }

    const int B = CACHE_BLOCK_SIZE;
    const int S = CACHE_NUM_SETS;

    int block_addr = addr / B;
    int index      = block_addr % S;
    unsigned long long tag =
        static_cast<unsigned long long>(block_addr / S);
    int offset     = addr % B;

    CacheLine &line = cache[index];

    // 3) 写命中：只写 cache，标记 dirty，不写主存
    if (line.valid && line.tag == tag) {
        cache_write_hits++;
        line.data[offset] = val;
        line.dirty        = true;
        return;
    }

    // 4) 写未命中：write-allocate
    cache_write_miss++;
    // 先把该组旧行（如 dirty）写回，再装入新块
    loadBlockIntoLine(index, tag, block_addr);

    CacheLine &newline = cache[index];
    newline.data[offset] = val;
    newline.dirty        = true;
    // 不写主存；由后续替换 / flush 决定什么时候写回
}

// 按地址读取 8 字节（小端）
bool Simulator::readWord(int addr, long long &out)
{
    unsigned long long u = 0;
    for (int i = 0; i < 8; ++i) {
        std::uint8_t b = 0;
        if (!readByte(addr + i, b)) {
            // readByte 已经通过 raiseException 记录异常
            return false;
        }
        u |= (static_cast<unsigned long long>(b) << (8 * i));
    }
    out = static_cast<long long>(u);
    return true;
}

// 按地址写 8 字节（小端）
void Simulator::writeWord(int addr, long long val)
{
    unsigned long long u = static_cast<unsigned long long>(val);
    for (int i = 0; i < 8; ++i) {
        std::uint8_t b = static_cast<std::uint8_t>((u >> (8 * i)) & 0xFF);
        writeByte(addr + i, b);
        if (pending_exc != EXC_NONE) {
            // 写入过程中如果发生异常（例如地址错误），立即停止
            return;
        }
    }
}

// =================== 程序加载 ===================
// =================== 程序加载底层：loadYoToMem ===================
// 只负责解析 .yo，并按地址写入 mem：
// - 不做 reset、不改 pc/寄存器
// - 根据 region 限制写入地址范围（防止覆盖内核/用户区越界）
void Simulator::loadYoToMem(std::istream &in, LoadRegion region)   // NEW
{
    std::string line;                                              // NEW
    while (std::getline(in, line)) {                               // NEW
        if (line.empty()) continue;                                // NEW

        auto colonPosition = line.find(':');                       // NEW
        if (colonPosition == std::string::npos) continue;          // NEW

        // 解析行首地址（0x????）                                   // NEW
        std::string addressPart = line.substr(0, colonPosition);   // NEW
        addressPart.erase(0, addressPart.find_first_not_of(" \t"));// NEW
        addressPart.erase(addressPart.find_last_not_of(" \t") + 1);// NEW

        int address = 0;                                           // NEW
        try {                                                      // NEW
            if (addressPart.rfind("0x", 0) == 0 ||                 // NEW
                addressPart.rfind("0X", 0) == 0) {                 // NEW
                address = std::stoi(addressPart, nullptr, 16);     // NEW
            } else {                                               // NEW
                continue;                                          // NEW
            }                                                      // NEW
        } catch (const std::invalid_argument&) {                   // NEW
            throw std::runtime_error("地址转换失败：包含非法字符。");// NEW
        } catch (const std::out_of_range&) {                       // NEW
            throw std::runtime_error("地址超出表示范围。");         // NEW
        } catch (...) {                                            // NEW
            throw std::runtime_error("发生未知异常，无法解析地址。");// NEW
        }                                                          // NEW

        // 根据 region 限制写入区域                                 // NEW
        auto addrAllowed = [&](int a) -> bool {                    // NEW
            switch (region) {                                      // NEW
                case LoadRegion::KernelOnly:                       // NEW
                    return (a >= KERN_MEM_BASE &&                  // NEW
                            a <  USER_MEM_BASE);                   // NEW
                case LoadRegion::UserOnly:                         // NEW
                    return (a >= USER_MEM_BASE);                   // NEW
                case LoadRegion::Any:                              // NEW
                default:                                           // NEW
                    return (a >= 0);                               // NEW
            }                                                      // NEW
        };                                                         // NEW

        if (!addrAllowed(address)) {                               // NEW
            throw std::runtime_error(                              // NEW
                "loadYoToMem: 行地址 " + addressPart +            // NEW
                " 不在允许的加载区间内（可能覆盖内核或写到用户区之前）。"); // NEW
        }                                                          // NEW

        // 去掉注释部分                                             // NEW
        std::string rest = line.substr(colonPosition + 1);         // NEW
        auto barPosition = rest.find('|');                         // NEW
        if (barPosition != std::string::npos) {                    // NEW
            rest = rest.substr(0, barPosition);                    // NEW
        }                                                          // NEW

        // 提取十六进制字节                                         // NEW
        std::string hexPart;                                       // NEW
        for (char c : rest) {                                      // NEW
            if (std::isxdigit(static_cast<unsigned char>(c))) {    // NEW
                hexPart.push_back(c);                              // NEW
            }                                                      // NEW
        }                                                          // NEW

        if (hexPart.empty()) continue;                             // NEW

        if (hexPart.size() % 2 != 0) {                             // NEW
            throw std::runtime_error("机器码长度不是偶数，语法错误。");// NEW
        }                                                          // NEW

        // 逐字节写入内存，必要时再次检查地址是否仍在合法区间内      // NEW
        for (std::size_t i = 0; i < hexPart.size(); i += 2) {      // NEW
            std::string byteStr = hexPart.substr(i, 2);            // NEW
            std::uint8_t b =                                      // NEW
                static_cast<std::uint8_t>(std::stoi(byteStr, nullptr, 16)); // NEW

            if (!addrAllowed(address)) {                           // NEW
                throw std::runtime_error("loadYoToMem: 某条指令跨越了允许的内存边界。");// NEW
            }                                                      // NEW

            // 这里用 writeByte，可以复用 min/max_address 更新逻辑  // NEW
            writeByte(address, b);                                 // NEW
            address++;                                             // NEW

            // loader 视为“上电阶段”，这里不指望 pending_exc 工作   // NEW
        }                                                          // NEW
    }                                                              // NEW
}                                                                  // NEW

// =================== bootWithKernel：上电 + 烧内核 ===================
// - 重置整台机器（寄存器 / cc / stat / mode / mem）
// - 只允许 kernel.yo 写入 [KERN_MEM_BASE, USER_MEM_BASE)
// - pc 默认从内核中最小地址开始执行
void Simulator::bootWithKernel(std::istream &kernel_in)           // NEW
{
    // 1. 完全重置 CPU 状态                                      // NEW
    stat = AOK;                                                   // NEW
    mode = MODE_KERNEL;                                           // NEW
    pending_exc = EXC_NONE;                                       // NEW

    pc = 0;                                                       // NEW

    cc[ZF] = 1;                                                   // NEW
    cc[SF] = 0;                                                   // NEW
    cc[OF] = 0;                                                   // NEW

    for (int i = 0; i < REG_COUNT; ++i) {                         // NEW
        regs[i] = 0;                                              // NEW
    }                                                             // NEW
    regs[RSP] = KERN_STACK_TOP;                                   // NEW

    // 2. 清空内存和地址范围                                     // NEW
    mem.clear();                                                  // NEW
    min_address = -1;                                             // NEW
    max_address = -1;                                             // NEW

    // 2.5 重置 Cache                                           // NEW
    resetCache();  

    // 3. 烧内核镜像（限制在内核地址区间）                       // NEW
    loadYoToMem(kernel_in, LoadRegion::KernelOnly);               // NEW

    // 4. 设置 PC 到内核入口：默认取内核中最小的地址             // NEW
    //[MOD] 4. 设置 PC 到内核入口：固定从 KERN_ENTRY 开始执行
    pc = KERN_ENTRY;
    // NEW
}                                                                 // NEW

// =================== loadUserProgram：加载用户程序 ===================
// - 在已有内核基础上加载用户 .yo：不重置 CPU，不清内核区
// - 只允许写入 [USER_MEM_BASE, +∞) 用户区
void Simulator::loadUserProgram(std::istream &user_in)            // NEW
{
    // 确保 loader 以内核权限写用户区                               // NEW
    mode = MODE_KERNEL;                                           // NEW
    pending_exc = EXC_NONE;                                       // NEW


    // 每次加载用户程序清空一次 Cache，避免旧的用户区内容干扰       // NEW
    resetCache();                                                 // NEW


    // 如需要“每次测试前清空用户区”，可以在这里遍历 mem，          // NEW
    // 删掉所有 addr >= USER_MEM_BASE 的条目。                     // NEW
    // 目前先简单：新的字节覆盖旧的。                               // NEW

    loadYoToMem(user_in, LoadRegion::UserOnly);                   // NEW

    // 不修改 pc / stat / 寄存器：让内核代码自己决定何时进入用户态   // NEW
}                                                                 // NEW





// =================== 取指 / 译码 ===================

// fetch：从 pc 位置取一条指令，填充 DecodedInstruction
// 出现非法指令 / 地址错误等，只调用 raiseException，不直接修改 stat
bool Simulator::fetch(DecodedInstruction &inst)
{
    if (stat != AOK) return false;

    // 初始化 inst
    inst.rA   = REG_NONE;
    inst.rB   = REG_NONE;
    inst.valC = 0;
    inst.valP = pc;
    int nextPC = pc;

    std::uint8_t specifierByte = 0;
    if (!readByte(nextPC, specifierByte)) {
        // 地址错误等异常已通过 raiseException 标记
        return false;
    }

    inst.icode = (specifierByte >> 4) & 0xF;
    inst.ifun  = specifierByte & 0xF;
    nextPC++;

    switch (inst.icode) {
        case HALT:
        case NOP:
        case RET:
        case SYS:
        case IRET:
            // 无额外字段
            break;

        case RRMOVQ:
        case OPQ:
        case PUSHQ:
        case POPQ: {
            std::uint8_t regByte = 0;
            if (!readByte(nextPC, regByte)) return false;
            inst.rA = (regByte >> 4) & 0xF;
            inst.rB = regByte & 0xF;
            nextPC++;
            break;
        }

        case JXX:
        case CALL: {
            long long dest = 0;
            if (!readWord(nextPC, dest)) return false;
            inst.valC = dest;
            nextPC += 8;
            break;
        }

        case IRMOVQ:
        case RMMOVQ:
        case MRMOVQ: {
            std::uint8_t regByte = 0;
            if (!readByte(nextPC, regByte)) return false;
            inst.rA = (regByte >> 4) & 0xF;
            inst.rB = regByte & 0xF;
            nextPC++;
            long long dest = 0;
            if (!readWord(nextPC, dest)) return false;
            inst.valC = dest;
            nextPC += 8;
            break;
        }

        default:
            // 非法 icode：非法指令异常
            raiseException(EXC_INS);
            return false;
    }

    inst.valP = nextPC;
    return true;
}

// =================== 异常处理：handleException ===================

void Simulator::handleException(int exc, int fault_pc)
{
    if (exc == EXC_NONE) {
        return;
    }

    int this_exc = exc;

    // ★★★ 很关键：进入内核前清空 pending_exc
    pending_exc = EXC_NONE;

    // -------- 1. 采样当前上下文（TrapContext） --------
    struct TrapContext {
        int        old_mode;
        long long  old_rsp;
        int        old_stat;
        int        old_zf, old_sf, old_of;
        int        fault_pc;
    };

    TrapContext ctx;
    ctx.old_mode = mode;
    ctx.old_rsp  = regs[RSP];
    ctx.old_stat = stat;
    ctx.old_zf   = cc[ZF];
    ctx.old_sf   = cc[SF];
    ctx.old_of   = cc[OF];
    ctx.fault_pc = fault_pc;

    // -------- 2. 切换到内核态 + 选择内核栈 --------
    mode = MODE_KERNEL;

    long long ksp;
    if (ctx.old_mode == MODE_USER) {
        // 用户态异常：切到内核栈顶
        ksp = KERN_STACK_TOP;
    } else {
        // 内核态异常：沿用当前栈
        ksp = ctx.old_rsp;
    }

    // -------- 3. 在内核栈上压入 trap frame --------
    auto push_word = [&](long long v) -> bool {
        ksp -= 8;
        writeWord(static_cast<int>(ksp), v);
        if (pending_exc != EXC_NONE) {
            return false;
        }
        return true;
    };

    // 约定 trap frame 布局（从低地址到高地址）：
    //   push: old_mode, old_of, old_sf, old_zf, old_stat, fault_pc, old_rsp
    // 栈顶 [rsp] 是最后 push 的 old_rsp
    if (!push_word(ctx.old_mode)   ||
        !push_word(ctx.old_of)     ||
        !push_word(ctx.old_sf)     ||
        !push_word(ctx.old_zf)     ||
        !push_word(ctx.old_stat)   ||
        !push_word(ctx.fault_pc)   ||
        !push_word(ctx.old_rsp)) {

        // 压栈失败：视为致命错误
        stat = ADR;
        pending_exc = EXC_NONE;
        return;
    }

    // 更新内核栈指针
    regs[RSP] = ksp;

    // -------- 4. 将异常码通过 rax 传给 handler --------
    regs[0] = static_cast<long long>(this_exc);  // rax = exc

    // -------- 5. 从异常向量表读取 handler 地址 --------
    auto read_vector_entry = [&](int exc_code, long long &handler_addr) -> bool {
        int vec_addr = KERN_VEC_BASE + 8 * exc_code;
        long long val = 0;
        if (!readWord(vec_addr, val)) {
            return false;
        }
        handler_addr = val;
        return true;
    };


    long long handler_addr = 0;
    if (!read_vector_entry(this_exc, handler_addr)) {
        // 向量表损坏：致命错误
        stat = ADR;
        pending_exc = EXC_NONE;
        return;
    }

    // -------- 6. 跳转到 handler，开始执行内核异常处理程序 --------
    pc = static_cast<int>(handler_addr);
    stat = AOK;
    pending_exc = EXC_NONE;
}

// =================== IRET 对偶：popTrapFrame ===================

// 从内核栈弹出 trap frame，恢复上下文
bool Simulator::popTrapFrame(){
    if (inUserMode()) {
        // 用户态执行 IRET/popf -> 非法
        raiseException(EXC_INS);
        return false;
    }

    long long ksp = regs[RSP];

    auto pop_word = [&](long long &v) -> bool {
        long long tmp = 0;
        if (!readWord(static_cast<int>(ksp), tmp)) {
            return false;
        }
        if (pending_exc != EXC_NONE) {
            return false;
        }
        v = tmp;
        ksp += 8;
        return true;
    };

    // 对应 push 顺序：old_mode, old_of, old_sf, old_zf, old_stat, fault_pc, old_rsp
    long long old_rsp, fault_pc, old_stat_ll, zf_ll, sf_ll, of_ll, mode_ll;

    if (!pop_word(old_rsp)      ||
        !pop_word(fault_pc)     ||
        !pop_word(old_stat_ll)  ||
        !pop_word(zf_ll)        ||
        !pop_word(sf_ll)        ||
        !pop_word(of_ll)        ||
        !pop_word(mode_ll)) {

        stat = ADR;
        return false;
    }

    regs[RSP] = ksp;

    mode   = static_cast<int>(mode_ll);
    cc[ZF] = static_cast<int>(zf_ll);
    cc[SF] = static_cast<int>(sf_ll);
    cc[OF] = static_cast<int>(of_ll);
    stat   = static_cast<int>(old_stat_ll);
    pc     = static_cast<int>(fault_pc);

    pending_exc = EXC_NONE;
    return true;
}

// =================== 执行一条指令：decode_execute ===================

int Simulator::decode_execute()
{
    if (stat != AOK) {
        return stat;
    }

    // ★★★ 关键：如果 PC 跳进了用户区，而当前还在内核态，就自动切到用户态
    if (pc >= USER_MEM_BASE && pc < USER_MEM_LIMIT && inKernelMode()) {
        mode = MODE_USER;
    }

    // 每条指令开始前清空挂起异常
    pending_exc = EXC_NONE;

    int old_pc = pc;  // 记录当前指令起始地址

    // 1. 取指
    if (!fetch(current_inst)) {
        if (pending_exc != EXC_NONE) {
            handleException(pending_exc, old_pc);
        }
        return stat;
    }

    const DecodedInstruction &inst = current_inst;

    // 条件判断函数（用于 JXX / RRMOVQ）
    auto condition_fn = [&]() -> bool {
        bool zf = cc[ZF];
        bool sf = cc[SF];
        bool of = cc[OF];

        switch (inst.ifun) {
            case 0: return true;
            case 1: return (sf ^ of) || zf;        // <=
            case 2: return sf ^ of;                // <
            case 3: return zf;                     // ==
            case 4: return !zf;                    // !=
            case 5: return !(sf ^ of);             // >=
            case 6: return !(sf ^ of) && !zf;      // >
            default:
                raiseException(EXC_INS);
                return false;
        }
    };

    // 2. 执行
    switch (inst.icode) {
        case HALT: {
            stat = HLT;
            break;
        }

        case NOP: {
            pc = inst.valP;
            break;
        }

        case IRMOVQ: {
            if (inst.rB < 0 || inst.rB >= REG_COUNT) {
                raiseException(EXC_INS);
                break;
            }
            regs[inst.rB] = inst.valC;
            pc = inst.valP;
            break;
        }

        case RRMOVQ: {
            if (inst.rB < 0 || inst.rB >= REG_COUNT ||
                inst.rA < 0 || inst.rA >= REG_COUNT) {
                raiseException(EXC_INS);
                break;
            }

            bool cond = condition_fn();
            if (pending_exc != EXC_NONE) break;

            if (cond) {
                regs[inst.rB] = regs[inst.rA];
            }
            pc = inst.valP;
            break;
        }

        case RMMOVQ: {
            if (inst.rB < 0 || inst.rB >= REG_COUNT ||
                inst.rA < 0 || inst.rA >= REG_COUNT) {
                raiseException(EXC_INS);
                break;
            }

            long long address = inst.valC + regs[inst.rB];
            writeWord(static_cast<int>(address), regs[inst.rA]);
            if (pending_exc != EXC_NONE) break;

            pc = inst.valP;
            break;
        }

        case MRMOVQ: {
            if (inst.rB < 0 || inst.rB >= REG_COUNT ||
                inst.rA < 0 || inst.rA >= REG_COUNT) {
                raiseException(EXC_INS);
                break;
            }

            long long address = inst.valC + regs[inst.rB];
            long long val = 0;
            if (!readWord(static_cast<int>(address), val)) break;
            if (pending_exc != EXC_NONE) break;

            regs[inst.rA] = val;
            pc = inst.valP;
            break;
        }

        case PUSHQ: {
            if (inst.rA < 0 || inst.rA >= REG_COUNT) {
                raiseException(EXC_INS);
                break;
            }

            long long val = regs[inst.rA];
            regs[RSP] -= 8;
            writeWord(static_cast<int>(regs[RSP]), val);
            if (pending_exc != EXC_NONE) break;

            pc = inst.valP;
            break;
        }

        case POPQ: {
            if (inst.rA < 0 || inst.rA >= REG_COUNT) {
                raiseException(EXC_INS);
                break;
            }

            long long old_rsp = regs[RSP];
            long long val = 0;
            if (!readWord(static_cast<int>(old_rsp), val)) break;
            if (pending_exc != EXC_NONE) break;

            long long new_rsp = old_rsp + 8;
            if (inst.rA == RSP) {
                regs[RSP] = val;
            } else {
                regs[RSP] = new_rsp;
                regs[inst.rA] = val;
            }

            pc = inst.valP;
            break;
        }

        case RET: {
            long long val = 0;
            if (!readWord(static_cast<int>(regs[RSP]), val)) break;
            if (pending_exc != EXC_NONE) break;

            regs[RSP] += 8;
            pc = static_cast<int>(val);
            break;
        }

        case CALL: {
            regs[RSP] -= 8;
            writeWord(static_cast<int>(regs[RSP]), inst.valP);
            if (pending_exc != EXC_NONE) break;

            pc = static_cast<int>(inst.valC);
            break;
        }

        case OPQ: {
            if (inst.rB < 0 || inst.rB >= REG_COUNT ||
                inst.rA < 0 || inst.rA >= REG_COUNT) {
                raiseException(EXC_INS);
                break;
            }

            long long a = regs[inst.rA];
            long long b = regs[inst.rB];
            long long res = 0;

            switch (inst.ifun) {
                case 0: res = a + b; break;
                case 1: res = b - a; break;
                case 2: res = b & a; break;
                case 3: res = b ^ a; break;
                default:
                    raiseException(EXC_INS);
                    break;
            }

            if (pending_exc != EXC_NONE) break;

            regs[inst.rB] = res;

            cc[ZF] = (res == 0);
            cc[SF] = (res < 0);

            if (inst.ifun == 0 || inst.ifun == 1) {
                bool sa = (a < 0);
                bool sb = (b < 0);
                bool sr = (res < 0);
                if (inst.ifun == 0) {
                    cc[OF] = (sa == sb) && (sr != sa);
                } else {
                    cc[OF] = (sa != sb) && (sr != sb);
                }
                if (cc[OF]) raiseException(EXC_ARITH);
            } else {
                cc[OF] = 0;
            }

            pc = inst.valP;
            break;
        }

        case JXX: {
            bool cond = condition_fn();
            if (pending_exc != EXC_NONE) break;

            if (cond) {
                pc = static_cast<int>(inst.valC);
            } else {
                pc = inst.valP;
            }
            break;
        }

        case SYS: {
    // 根据 ifun 区分不同的系统调用类型
    switch (inst.ifun) {
        case 0:
            // SYS ifun=0：例如普通系统调用入口
            // TODO: 换成你自己定义的异常码
            raiseException(EXC_SYS_MOVREG);        // 示例：普通 syscall 异常码
            break;
        case 1:
            // SYS ifun=1：例如 SYSRET / 特殊返回
            // TODO: 换成你自己定义的异常码
            raiseException(EXC_SYSRET);     // 示例：sysret 异常码
            break;
        default:
            // 其他 ifun：非法指令
            raiseException(EXC_INS);
            break;
    }

    // 无论哪种 SYS，都把 PC 先推进到下一条，异常 handler 里用 trap frame 的 fault_pc 决定返回点
    pc = inst.valP;
    break;
}

        case IRET: {
            // IRET 是特权指令，只允许在内核态执行
            if (inUserMode()) {
                raiseException(EXC_INS);
                break;
            }

            if (!popTrapFrame()) {
                // popTrapFrame 内部可能设置 stat=ADR
                break;
            }
            // popTrapFrame 已恢复 pc/stat/mode/cc/rsp
            break;
        }

        default: {
            raiseException(EXC_INS);
            break;
        }
    }

    // 3. 指令尾部：统一处理挂起的异常
    if (pending_exc != EXC_NONE) {
        int fault_pc = old_pc;
        // 对于 SYS，使用下一条指令地址作为“返回点”
        if (current_inst.icode == SYS) {
            fault_pc = current_inst.valP;
        }
        handleException(pending_exc, fault_pc);
    }

    return stat;
}

// =================== 主循环：run ===================

void Simulator::run()
{
    std::vector<json> logs;

    while (true) {
        int s = decode_execute();
        logs.push_back(dumpState(false));
        logs.push_back(dumpState());

         if (s != AOK) {
            flushCacheToMem();
            // 终止这一帧：再 dump 一次，完整 MEM（包括 0），覆盖刚才那条
            logs.back() = dumpState(true);
            break;
        }
    }

    json out = logs;
    std::cout << out.dump(4);
}

// =================== dumpState ===================


json Simulator::dumpState(bool includeMem) const {
    json j;

    // --------- PC / STAT / 模式 / 异常 ---------
    j["PC"]   = pc;
    j["STAT"] = stat;

    // 模式
    json modeObj;
    modeObj["raw"]  = mode;
    modeObj["text"] = (mode == MODE_KERNEL ? "KERNEL" : "USER");
    j["MODE"] = modeObj;

    // 异常
    auto excName = [&](int exc_code) -> std::string {
        switch (exc_code) {
            case EXC_NONE:        return "NONE";
            case EXC_ADR:         return "ADR";
            case EXC_INS:         return "INS";
            case EXC_ARITH:       return "ARITH";
            case EXC_SYS_MOVREG:  return "SYS_MOVREG";
            case EXC_SYSRET:      return "SYS_RET";
            default:              return "UNKNOWN";
        }
    };

    json excObj;
    excObj["code"] = pending_exc;
    excObj["text"] = excName(pending_exc);
    j["EXC"] = excObj;

    // --------- INST ---------
    auto icodeName = [&](int icode) -> std::string {
        switch (icode) {
            case HALT:    return "HALT";
            case NOP:     return "NOP";
            case RRMOVQ:  return "RRMOVQ";
            case IRMOVQ:  return "IRMOVQ";
            case RMMOVQ:  return "RMMOVQ";
            case MRMOVQ:  return "MRMOVQ";
            case OPQ:     return "OPQ";
            case JXX:     return "JXX";
            case CALL:    return "CALL";
            case RET:     return "RET";
            case PUSHQ:   return "PUSHQ";
            case POPQ:    return "POPQ";
            case SYS:     return "SYS";
            case IRET:    return "IRET";
            default:      return "INVALID";
        }
    };

    auto ifunName = [&](int icode, int ifun) -> std::string {
        if (icode == OPQ) {
            switch (ifun) {
                case 0: return "ADDQ";
                case 1: return "SUBQ";
                case 2: return "ANDQ";
                case 3: return "XORQ";
                default: return "OPQ-INVALID";
            }
        } else if (icode == JXX || icode == RRMOVQ) {
            switch (ifun) {
                case 0: return "DEFAULT";
                case 1: return "<= / LE";
                case 2: return "< / L";
                case 3: return "== / E";
                case 4: return "!= / NE";
                case 5: return ">= / GE";
                case 6: return "> / G";
                default: return "J/CMOV-INVALID";
            }
        }
        return "";
    };

    json instObj;
    instObj["icode"]      = current_inst.icode;
    instObj["ifun"]       = current_inst.ifun;
    instObj["icode_text"] = icodeName(current_inst.icode);
    instObj["ifun_text"]  = ifunName(current_inst.icode, current_inst.ifun);
    instObj["rA"]         = current_inst.rA;
    instObj["rB"]         = current_inst.rB;
    instObj["valC"]       = current_inst.valC;
    instObj["valP"]       = current_inst.valP;

    {
        std::string dis;
        dis += icodeName(current_inst.icode);
        std::string ifunStr = ifunName(current_inst.icode, current_inst.ifun);
        if (!ifunStr.empty()) {
            dis += "(" + ifunStr + ")";
        }
        if (current_inst.rA != REG_NONE || current_inst.rB != REG_NONE) {
            dis += " rA=" + std::to_string(current_inst.rA);
            dis += " rB=" + std::to_string(current_inst.rB);
        }
        if (current_inst.valC != 0) {
            dis += " valC=" + std::to_string(current_inst.valC);
        }
        instObj["disasm"] = dis;
    }
    j["INST"] = instObj;

    // --------- CC ---------
    json ccObj;
    ccObj["ZF"] = cc[ZF];
    ccObj["SF"] = cc[SF];
    ccObj["OF"] = cc[OF];
    j["CC"] = ccObj;

    // --------- REG ---------
    static const char* regNames[REG_COUNT] = {
        "rax", "rcx", "rdx", "rbx",
        "rsp", "rbp", "rsi", "rdi",
        "r8",  "r9",  "r10", "r11",
        "r12", "r13", "r14"
    };

    json regObj;
    for (int i = 0; i < REG_COUNT; ++i) {
        regObj[regNames[i]] = regs[i];
    }
    j["REG"] = regObj;

    // --------- MEM：只有 includeMem==true 才输出，而且输出“完整内存” ---------
    // --------- 内存：按 8 字节对齐输出 ---------
    json memObj;

    // 不管 includeMem 是 true/false，都要有 MEM 字段，只是策略不同：
    if (max_address >= 0) {
        int upper = ((max_address + 7) / 8) * 8;
        for (int addr = 0; addr <= upper; addr += 8) {
            unsigned long long u = 0;
            for (int k = 0; k < 8; ++k) {
                auto it = mem.find(addr + k);
                std::uint8_t byte = (it == mem.end() ? 0 : it->second);
                u |= (static_cast<unsigned long long>(byte) << (8 * k));
            }

            // includeMem == false  -> 只输出非 0（稀疏视图）
            // includeMem == true   -> 全部输出（包括 0 值）
            if (includeMem || u != 0ULL) {
                long long v = static_cast<long long>(u);
                memObj[std::to_string(addr)] = v;
            }
        }
    }
    j["MEM"] = memObj;   // 始终有 MEM 键，只是可能为空对象 {}


    // --------- CACHE 统计信息 ---------
    json cacheObj;
    cacheObj["enabled"]       = cache_enabled;
    cacheObj["block_size"]    = CACHE_BLOCK_SIZE;
    cacheObj["num_sets"]      = CACHE_NUM_SETS;
    cacheObj["read_hits"]     = cache_read_hits;
    cacheObj["read_misses"]   = cache_read_miss;
    cacheObj["write_hits"]    = cache_write_hits;
    cacheObj["write_misses"]  = cache_write_miss;
    cacheObj["write_backs"]   = cache_write_backs;   // ★ 被替换/flush 时写回主存的次数


    j["CACHE"] = cacheObj;

    return j;

}






int main(int argc, char** argv)                                   // CHANGED
{
    if (argc != 3) {                                              // NEW
        std::cerr << "Usage: " << argv[0]                         // NEW
                  << " <kernel.yo> <user.yo>\n";                  // NEW
        return 1;                                                 // NEW
    }                                                             // NEW

    std::ifstream kernel_in(argv[1]);                             // NEW
    if (!kernel_in) {                                             // NEW
        std::cerr << "Failed to open kernel image: "              // NEW
                  << argv[1] << "\n";                             // NEW
        return 1;                                                 // NEW
    }                                                             // NEW

    std::ifstream user_in(argv[2]);                               // NEW
    if (!user_in) {                                               // NEW
        std::cerr << "Failed to open user image: "                // NEW
                  << argv[2] << "\n";                             // NEW
        return 1;                                                 // NEW
    }                                                             // NEW

    Simulator sim;                                                // NEW

    // 阶段 1：上电 + 烧内核（写入 [KERN_MEM_BASE, USER_MEM_BASE)）   // NEW
    sim.bootWithKernel(kernel_in);                               // NEW

    // （可选）这里可以 dump 一次内核状态到 stderr 调试：            // NEW
    // std::cerr << "[after kernel boot]\n"                        // NEW
    //           << sim.dumpState().dump(2) << "\n";               // NEW

    // 阶段 2：加载用户程序（写入 [USER_MEM_BASE, +∞)）              // NEW
    sim.loadUserProgram(user_in);                                 // NEW

    // 阶段 3：开始执行（从 kernel entry 开始）                      // NEW
    sim.run();                                                    // NEW

    return 0;                                                     // NEW
}