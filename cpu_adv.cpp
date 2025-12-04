#include "cpu_adv.h"

//public类函数实现
// 初始化
Simulator::Simulator(): pc(0),stat(AOK),mode(MODE_KERNEL),pending_exc(EXC_NONE) {
    //初始化列表：条件码，寄存器，内存，cache

    cc[ZF] = 1;
    cc[SF] = 0;
    cc[OF] = 0;

    for (int i = 0; i < REG_COUNT; ++i) {
        regs[i] = 0;
    }
    regs[RSP] = KERN_STACK_TOP;

    mem.clear();
    min_address = -1;
    max_address = -1;

    resetCache();
}

//上电，加载内核内存（只能写入内核区域）
void Simulator::bootWithKernel(std::istream &kernel_in){

    loadYoToMem(kernel_in, LoadRegion::KernelOnly);  
    pc = KERN_ENTRY;

}                                                     

//在已有内核基础上加载用户内存
void Simulator::loadUserProgram(std::istream &user_in)       
{                      
    mode = MODE_KERNEL;                                      
    pending_exc = EXC_NONE;                                   

    flushCacheToMem();
    resetCache();                            
    loadYoToMem(user_in, LoadRegion::UserOnly);      
}                                                                 

//解码和执行在一起做掉，从取指一直到执行完成，照顾完一条指令的一生，返回最终stat
int Simulator::decode_execute()
{
    if (stat != AOK) {
        return stat;
    }

    //清空与init
    if (pc >= USER_MEM_BASE && pc < USER_MEM_LIMIT && inKernelMode()) {
        mode = MODE_USER;
    }
    pending_exc = EXC_NONE;
    const DecodedInstruction &inst = current_inst;
    int old_pc = pc;  

    //1.取值，如果有异常，直接去处理。
    if (!fetch(current_inst)) {
        if (pending_exc != EXC_NONE) {
            handleException(pending_exc, old_pc);
        }
        return stat;
    }

    //2.0 开始执行前准备一个小工具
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
                    raiseException(EXC_SYS_MOVREG);     
                    break;
                case 1:
                    raiseException(EXC_SYSRET);    
                break;
            default:
                raiseException(EXC_INS);
                break;
            }

            pc = inst.valP;//并不一定是真的pc
            break;
        }
        case IRET: {
            // IRET 是特权指令，只允许在内核态执行
            if (inUserMode()) {
                raiseException(EXC_INS);
                break;
            }

            if (!popTrapFrame()) {
                break;
            }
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

//循环取指令，最后输出完整mem。
void Simulator::run()
{
    std::vector<json> logs;

    while (true) {
        int s = decode_execute();
        logs.push_back(dumpState(false));
        logs.push_back(dumpState());

         if (s != AOK) {
            flushCacheToMem();
            logs.back() = dumpState(true);
            break;
        }
    }

    json out = logs;
    std::cout << out.dump(4);
}


//加载内存
void Simulator::loadYoToMem(std::istream &in, LoadRegion region)
{
    bool old_cache_enabled = cache_enabled;
    cache_enabled = false;   // ★ loader 阶段直接写主存

    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;

        auto colonPosition = line.find(':');
        if (colonPosition == std::string::npos) continue;

        // 解析行首地址（0x????）
        std::string addressPart = line.substr(0, colonPosition);
        addressPart.erase(0, addressPart.find_first_not_of(" \t"));
        addressPart.erase(addressPart.find_last_not_of(" \t") + 1);

        int address = 0;
        try {
            if (addressPart.rfind("0x", 0) == 0 ||
                addressPart.rfind("0X", 0) == 0) {
                address = std::stoi(addressPart, nullptr, 16);
            } else {
                continue;
            }
        } catch (const std::invalid_argument&) {
            throw std::runtime_error("地址转换失败：包含非法字符。");
        } catch (const std::out_of_range&) {
            throw std::runtime_error("地址超出表示范围。");
        } catch (...) {
            throw std::runtime_error("发生未知异常，无法解析地址。");
        }

        // 根据 region 限制写入区域
        auto addrAllowed = [&](int a) -> bool {
            switch (region) {
                case LoadRegion::KernelOnly:
                    return (a >= KERN_MEM_BASE &&
                            a <  USER_MEM_BASE);
                case LoadRegion::UserOnly:
                    return (a >= USER_MEM_BASE);
                case LoadRegion::Any:
                default:
                    return (a >= 0);
            }
        };

        if (!addrAllowed(address)) {
            throw std::runtime_error(
                "loadYoToMem: 行地址 " + addressPart +
                " 不在允许的加载区间内（可能覆盖内核或写到用户区之前）。");
        }

        // 去掉注释部分
        std::string rest = line.substr(colonPosition + 1);
        auto barPosition = rest.find('|');
        if (barPosition != std::string::npos) {
            rest = rest.substr(0, barPosition);
        }

        // 提取十六进制字节
        std::string hexPart;
        for (char c : rest) {
            if (std::isxdigit(static_cast<unsigned char>(c))) {
                hexPart.push_back(c);
            }
        }

        if (hexPart.empty()) continue;

        if (hexPart.size() % 2 != 0) {
            throw std::runtime_error("机器码长度不是偶数，语法错误。");
        }

        // 逐字节写入内存，必要时再次检查地址是否仍在合法区间内
        for (std::size_t i = 0; i < hexPart.size(); i += 2) {
            std::string byteStr = hexPart.substr(i, 2);
            std::uint8_t b =
                static_cast<std::uint8_t>(std::stoi(byteStr, nullptr, 16));

            if (!addrAllowed(address)) {
                throw std::runtime_error("loadYoToMem: 某条指令跨越了允许的内存边界。");
            }

            // 这里用 writeByte，可以复用 min/max_address 更新逻辑
            writeByte(address, b);
            address++;

            // loader 视为“上电阶段”，这里不指望 pending_exc 工作
        }
    }

    cache_enabled = old_cache_enabled;   // ★ 恢复原设置
}

// 按地址读取一个字节（带权限检查 & 异常）
bool Simulator::readByte(int addr, std::uint8_t &out)
{
    // 1) 权限检查
    if (!canAccessAddress(addr)) {
        raiseException(EXC_ADR);
        return false;
    }

    // 2) 不启用 cache：直接访问主存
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

    // 3) 在这一组的所有 way 中查找 hit
    int hitWay = -1;
    for (int w = 0; w < CACHE_WAYS; ++w) {
        CacheLine &line = cache[index][w];
        if (line.valid && line.tag == tag) {
            hitWay = w;
            break;
        }
    }

    if (hitWay != -1) {
        // 命中
        cache_read_hits++;
        out = cache[index][hitWay].data[offset];

        // 更新 LRU：最近用了 hitWay，所以“另一个”是 LRU
        cache_lru[index] = 1 - hitWay;
        return true;
    }

    // 4) miss：先选 victim way
    cache_read_miss++;

    int victimWay = -1;

    // 4.1 如果有空行（valid == false），优先用空行
    for (int w = 0; w < CACHE_WAYS; ++w) {
        if (!cache[index][w].valid) {
            victimWay = w;
            break;
        }
    }

    // 4.2 否则根据 LRU bit 选择 victim
    if (victimWay == -1) {
        victimWay = cache_lru[index];
    }

    // 5) 在 victim way 上加载新块（会自动写回旧 dirty 块）
    loadBlockIntoLine(index, victimWay, tag, block_addr);

    // 新加载的这一 way 现在是 MRU，因此另一个 way 是 LRU
    cache_lru[index] = 1 - victimWay;

    out = cache[index][victimWay].data[offset];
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

    // 2) 不启用 cache：直接写主存（行为与之前一致）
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

    // 3) 在这一组所有 way 中查找写命中
    int hitWay = -1;
    for (int w = 0; w < CACHE_WAYS; ++w) {
        CacheLine &line = cache[index][w];
        if (line.valid && line.tag == tag) {
            hitWay = w;
            break;
        }
    }

    if (hitWay != -1) {
        // 写命中：只写 cache，标 dirty，不写主存
        cache_write_hits++;
        CacheLine &line = cache[index][hitWay];
        line.data[offset] = val;
        line.dirty        = true;

        // 更新 LRU：另一个 way 成为 LRU
        cache_lru[index] = 1 - hitWay;
        return;
    }

    // 4) 写未命中：write-allocate，需要选一个 victim 先装块
    cache_write_miss++;

    int victimWay = -1;

    // 4.1 有空行就用空行
    for (int w = 0; w < CACHE_WAYS; ++w) {
        if (!cache[index][w].valid) {
            victimWay = w;
            break;
        }
    }

    // 4.2 否则用 LRU bit 选 victim
    if (victimWay == -1) {
        victimWay = cache_lru[index];
    }

    // 5) 在 victim way 装入新块（自动写回旧 dirty 块）
    loadBlockIntoLine(index, victimWay, tag, block_addr);

    CacheLine &newline = cache[index][victimWay];
    newline.data[offset] = val;
    newline.dirty        = true;

    // 新写的这一 way 现在是 MRU
    cache_lru[index] = 1 - victimWay;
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

//取值->解析指令，有异常就挂起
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

//json导出，输入开关的含义是在最后halt的时候输出程序的全部mem，包括0部分。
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

/*===========异常部分函数============*/
//挂起异常
void Simulator::raiseException(int exc)
{
    if (exc == EXC_NONE) return;          // 无异常就忽略

    // 只记录第一条异常：后续异常不覆盖
    if (pending_exc == EXC_NONE) {
        pending_exc = exc;
    }
}

//处理异常，从exc-code查idt，跳到handler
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

        stat = ADR;
        pending_exc = EXC_NONE;
        return;
    }

    // 更新内核栈指针
    regs[RSP] = ksp;

    // -------- 4. 将异常码通过 rax 传给 handler --------
    if (this_exc != EXC_SYS_MOVREG && this_exc != EXC_SYSRET) {
        regs[0] = static_cast<long long>(this_exc);  // rax = exc
    }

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

// 从内核栈弹出 trap frame，恢复上下文
bool Simulator::popTrapFrame() {
    if (inUserMode()) {
        raiseException(EXC_INS);
        return false;
    }

    long long ksp = regs[RSP];

    auto pop_word = [&](long long &v) -> bool {
        long long tmp = 0;
        if (!readWord((int)ksp, tmp)) return false;
        if (pending_exc != EXC_NONE)  return false;
        v = tmp;
        ksp += 8;
        return true;
    };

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

    // 这里区分：原来是用户态，RSP 应该恢复到用户栈；
    // 原来是内核态，就继续用当前的内核栈（ksp）
    if (mode_ll == MODE_USER) {
        regs[RSP] = old_rsp;   // 回到用户栈
    } else {
        regs[RSP] = ksp;       // 继续沿用内核栈
    }

    mode   = (int)mode_ll;
    cc[ZF] = (int)zf_ll;
    cc[SF] = (int)sf_ll;
    cc[OF] = (int)of_ll;
    stat   = (int)old_stat_ll;
    pc     = (int)fault_pc;

    pending_exc = EXC_NONE;
    return true;
}

/*===========cache部分函数============*/
//cache初始化清空
void Simulator::resetCache() {
    for (int i = 0; i < CACHE_NUM_SETS; ++i) {
        cache_lru[i] = 0;

        for (int w = 0; w < CACHE_WAYS; ++w) {
            cache[i][w].valid = false;
            cache[i][w].dirty = false;
            cache[i][w].tag   = 0;
            for (int b = 0; b < CACHE_BLOCK_SIZE; ++b) {
                cache[i][w].data[b] = 0;
            }
        }
    }

    cache_read_hits    = 0;
    cache_read_miss    = 0;
    cache_write_hits   = 0;
    cache_write_miss   = 0;
    cache_write_backs  = 0;
}

//dirty写回
void Simulator::writeBackLine(int index,int way) {
    if (!cache_enabled) return;  

    CacheLine &line = cache[index][way];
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

        if (min_address == -1 || addr < min_address) min_address = addr;
        if (max_address == -1 || addr > max_address) max_address = addr;
    }

    line.dirty = false;
    cache_write_backs++;
}

//写回旧块，装入新块
void Simulator::loadBlockIntoLine(int index, int way,unsigned long long tag,int block_addr) {
    // 先把旧的（valid+dirty）写回主存
    //如果不需要写的话就不会写（dirty）
    writeBackLine(index, way);

    const int B = CACHE_BLOCK_SIZE;
    int base_addr = block_addr * B;
    CacheLine &line = cache[index][way];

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

// 将 cache 中所有 dirty 行写回主存，结束统一写回。
void Simulator::flushCacheToMem() {
    if (!cache_enabled) return;

    const int S = CACHE_NUM_SETS;
    for (int index = 0; index < S; ++index) {
        for (int way = 0; way < CACHE_WAYS; ++way) {
            writeBackLine(index, way);
        }
    }
}




int main(int argc, char** argv)
{
    if (argc != 3) {
        std::cerr << "Usage: " << argv[0]
                  << " <kernel.yo> <user.yo>\n";
        return 1;
    }

    std::ifstream kernel_in(argv[1]);
    if (!kernel_in) {
        std::cerr << "Failed to open kernel image: "
                  << argv[1] << "\n";
        return 1;
    }

    std::ifstream user_in(argv[2]);
    if (!user_in) {
        std::cerr << "Failed to open user image: "
                  << argv[2] << "\n";
        return 1;
    }

    Simulator sim;

    // 阶段 1：上电 + 烧内核（写入 [KERN_MEM_BASE, USER_MEM_BASE)）
    sim.bootWithKernel(kernel_in);

    // （可选）这里可以 dump 一次内核状态到 stderr 调试：
    // std::cerr << "[after kernel boot]\n"
    //           << sim.dumpState().dump(2) << "\n";

    // 阶段 2：加载用户程序（写入 [USER_MEM_BASE, +∞)）
    sim.loadUserProgram(user_in);

    // 阶段 3：开始执行（从 kernel entry 开始）
    sim.run();

    return 0;
}
