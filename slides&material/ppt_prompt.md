

### Slide 1 Prompt——封面

> 主题：Y86-64 模拟器拓展：ECF · Cache · Reloc Linker
> 类型：封面页，简洁、科技感
> 布局：居中大标题 + 下方个人信息
> 文本元素：
>
> * 大标题（居中，大字号）：
>   `Y86-64 模拟器拓展：ECF · Cache · Reloc Linker`
> * 副标题：
>   `ICS 期末大作业（深入理解计算机系统）》`
> * 右下角或左下角：
>
>   * 姓名：XXX
>   * 学号：XXX
>   * 课程：深入理解计算机系统（ICS）
>   * 指导老师：XXX
>   * 日期：2025 年 X 月 X 日
>     视觉风格：
> * 现代扁平 / 程序员风格，可以有一个简单的 CPU / 电路 / 终端图标做装饰。

---

### Slide 2 Prompt——项目梗概：结构扩展 + 实验平台

> 主题：项目梗概：在 Y86 上“做系统 + 做实验”
> 布局：左侧文字概览，右侧结构示意图。
> 左侧文字：
>
> * 基础：
>
>   * 课程提供的 Y86-64 单周期模拟器（支持基本指令集、寄存器、内存）。
> * 这个 PJ 有两个层面：
>
>   1. **结构扩展（Simulator 本身升级）**
>
>      * 加入 ECF & Kernel/User 二态；
>      * 加入 Data Cache 模型；
>      * 加入 User Reloc Linker。
>   2. **实验平台（demo 程序 + JSON 观测）**
>
>      * 6 个异常 demo：验证 INS/ADR/ARITH/HALT/SYS/INTR 的处理流程；
>      * 4 个 cache demo：验证时间/空间局部性和 2-way 的优化效果；
>      * user 程序重定位前后的行为验证。
> * 与 CS:APP 的对应：
>
>   * 第 8 章：Exceptional Control Flow → ECF + Kernel/User + syscall。
>   * 第 6 章：Memory Hierarchy → Cache 模型 + 局部性 demo。
>   * 第 7 章：Linking → Reloc Linker。
>     右侧图示：
> * 中央一个灰色矩形：`Y86 Baseline CPU`。
> * 三个彩色模块围绕它：
>
>   * 蓝色：`ECF & Kernel/User Mode`（箭头指向 CPU——改 ISA 和状态）。
>   * 绿色：`Data Cache Model`（画在 CPU 和内存之间）。
>   * 橙色：`User Reloc Linker`（画在 user.ys → user.yo → sim 之间）。
> * 图下方小字：`+ 多个 demo 程序作为实验验证（exceptions / locality / relocation）`。

---

### Slide 3 Prompt——整体框架：状态 · 功能模块 · JSON 日志

> 主题：整体框架：状态 · 功能模块 · JSON 日志
> 布局：三块内容：CPU 状态结构、功能模块划分、JSON 输出作为实验观察工具。
>
> 模块 1【状态结构（基于头文件的类成员）】
>
> * 标题：`CPU 状态（Simulator 成员变量）`
> * 列表：
>
>   * 基本状态：`pc`, `stat`, 条件码 `cc[ZF/SF/OF]`。
>   * 寄存器：`regs[15]`，模拟 rax..r14。
>   * 内存：`mem : std::map<int,uint8_t>`，稀疏物理内存。
>   * 扩展状态（为 ECF + 模式 + cache 服务）：
>
>     * `mode`：`MODE_KERNEL / MODE_USER`。
>     * `pending_exc`：挂起异常码 `EXC_*`。
>     * `current_inst`：当前译码指令 `DecodedInstruction`。
>     * cache 相关统计（后面单独介绍）。
>
> 模块 2【功能模块：状态之上的操作函数】
>
> * 标题：`功能模块：从加载到执行`
> * 弹点说明：
>
>   * 加载层：
>
>     * `bootWithKernel()`：重置+加载 kernel.yo 到 kernel 区。
>     * `loadUserProgram()`：在不重置 CPU 的前提下加载 user.yo。
>     * 内部统一使用 `loadYoToMem()`，支持 KernelOnly/UserOnly 区域控制。
>   * 内存访问层（**功能下沉的关键**）：
>
>     * `readByte/readWord`, `writeByte/writeWord`：
>
>       * 内部调用 `canAccessAddress()` 做权限检查 → 为 ECF 提供 EXC_ADR。
>       * 也是 cache 插入点（所有主存访问都从这里经过）。
>   * 指令流水层：
>
>     * `fetch()`：取指并填充 `DecodedInstruction`。
>     * `decode_execute()`：执行一条指令，更新 pc/regs/cc；尾部统一检查 `pending_exc` 并调用 `handleException()`。
>     * `handleException()` / `popTrapFrame()`：ECF 的核心逻辑。
>   * 运行总控：
>
>     * `run()`：循环调用 `decode_execute()`，在每条指令后调用 `dumpState()` 收集日志。
> * 特别强调一句：
>
>   * “我把 byte/word 读写下沉到专门的函数层，再加上统一的权限检查和 cache，这让后续增加 ECF 和 cache 时，只改这一个层次，大量指令逻辑可以保持不变。”
>
> 模块 3【JSON 输出：让模拟器变成“实验平台”】
>
> * 标题：`JSON 日志：可视化每一步 CPU 状态`
> * 要点：
>
>   * `dumpState(includeMem)` 输出：
>
>     * `PC/STAT/MODE/EXC`，`INST`（icode/ifun + disasm），`CC`，`REG`。
>     * `MEM`：按 8 字节对齐，支持稀疏视图和完整快照。
>     * `CACHE`：输出 cache 参数和统计量。
>   * `run()`：每条指令后 dump 一帧 JSON，终止前再输出一帧完整内存。
>   * 作用：
>
>     * 后面的 6 个异常 demo、4 个 cache demo，都通过这套 JSON 日志来观察 ECF/局部性/重定位效果，使这台 Y86 变成一个“可观测的实验平台”。

---

### Slide 4 Prompt——ECF 硬件布局：ISA/状态扩展 + Kernel 区 + 统一向量表

> 主题：ECF 硬件布局：ISA/异常码/状态扩展 & Kernel 内存区设计
> 布局：左侧讲 CPU 侧扩展（指令集 + 异常码 + 新状态），右侧讲内存中的 Kernel 区布局 + “统一异常向量表（Syscall 表 = IDT）”。
>
> 左侧【CPU 扩展：ISA + 异常相关状态】
>
> * 标题：`CPU 扩展：让 Y86“懂得异常”`
> * 指令集扩展：
>
>   * 新增两条指令：
>
>     * `SYS (icode = 0xC)`：系统调用入口；`ifun` 区分不同类型（如普通 syscall / sysret）。
>     * `IRET (icode = 0xD)`：异常/中断返回，**仅内核态允许执行**。
> * 异常码 `EXC_*`：
>
>   * `EXC_ADR`：地址异常（用户访问 kernel 区 / 非法地址）。
>   * `EXC_INS`：非法指令（坏 icode/ifun / 特权违规）。
>   * `EXC_ARITH`：算术异常（溢出）。
>   * `EXC_SYS_MOVREG / EXC_SYSRET`：两种 syscall 类型。
>   * `EXC_INTR`：预留中断。
> * 新增状态寄存器：
>
>   * `mode`：`MODE_KERNEL / MODE_USER`，通过 `inKernelMode()/inUserMode()` 使用。
>   * `pending_exc`：记录本条指令执行过程中第一个发生的异常。
> * 统一异常入口理念：
>
>   * 所有错误/系统调用都只调用 `raiseException(EXC_*)` 设置 `pending_exc`；
>   * 在 `decode_execute()` 尾部统一检查 `pending_exc`，调用 `handleException(exc, fault_pc)` 进入内核 handler。
>
> 右侧【Kernel 内存区 & 统一异常向量表（IDT = syscall table）】
>
> * 标题：`Kernel 内存区 & 统一异常向量表`
> * 内存划分：
>
>   * Kernel Space：`[0x0000, 0x2000)`
>
>     * 内核代码 / 数据；
>     * **异常向量表 `KERN_VEC_BASE = 0x0100`**；
>     * 内核栈，栈顶为 `KERN_STACK_TOP = 0x1FFF`。
>   * User Space：`[0x2000, 0x8000)`：用户程序 text/data/stack。
> * 统一异常向量表设计（**巧思**）：
>
>   * 一张表解决所有异常 + syscall：
>
>     * 表基址：`KERN_VEC_BASE`；
>     * 每个 `EXC` 占 8 字节：存对应 handler 的入口地址；
>     * 访问方式：
>
>       ```text
>       handler_addr = *(uint64_t *)(KERN_VEC_BASE + 8 * exc_code)
>       pc = handler_addr
>       mode = MODE_KERNEL
>       ```
>   * `EXC_ADR/INS/ARITH` → 异常 handler；
>   * `EXC_SYS_*` → syscall handler；
>   * `EXC_INTR` → 中断 handler。
> * 一句话高亮：
>
>   > “传统上 syscall 表和 IDT 可能是两套东西，
>   > 在我的设计里：**syscall 也是异常的一种**，
>   > 所以用一张统一的异常向量表同时充当 IDT 和 syscall 表，
>   > 简化了结构，也统一了 ECF 流程。”

---

### Slide 5 Prompt——ECF 动态流程：pending_exc → handleException → IRET

> 主题：ECF 动态流程：从异常产生到 IRET 返回
> 布局：上半部分画流程图，下半部分列关键步骤和状态变化。
>
> 上半部分【流程图（简图即可）】
>
> * 流程节点：
>
>   1. 用户态执行某条指令 / SYS / 内存访问。
>   2. 在执行过程中检测到错误或 syscall，调用 `raiseException(EXC_*)` 设置 `pending_exc`。
>   3. `decode_execute()` 尾部发现 `pending_exc != EXC_NONE`。
>   4. 调用 `handleException(exc, fault_pc)` 切换到内核：
>
>      * 切 `mode` → KERNEL；
>      * 压 trap frame；
>      * 查向量表，跳转到对应 handler。
>   5. 内核 handler 执行（更改寄存器/内存/stat 等）。
>   6. 内核执行 `IRET`。
>   7. `popTrapFrame()` 恢复用户态上下文（pc/mode/stat/cc/rsp）。
>   8. 返回用户态，从 fault_pc 或下一条指令继续。
> * 用颜色区分 User/KERNEL 两个区域，中间画一个“ECF 边界”。
>
> 下半部分【关键代码/状态要点】
>
> * Step 1：异常产生
>
>   * INS/ADR/ARITH/SYS/INTR 都用 `raiseException(EXC_*)` 记录，不直接改 `stat`。
>   * `pending_exc` 只保留第一条异常。
> * Step 2：decode_execute 尾部统一入口
>
>   * 伪代码：
>
>     ```text
>     if (pending_exc != EXC_NONE) {
>         fault_pc = 当前指令起始地址 (SYS 特殊：用 valP)
>         handleException(pending_exc, fault_pc)
>     }
>     ```
> * Step 3：handleException 细节
>
>   * 切换到 `MODE_KERNEL`，选择合适的栈（user 异常用内核栈顶）。
>   * 在内核栈上压 trap frame：old_mode, old_stat, ZF/SF/OF, fault_pc, old_rsp。
>   * 把 `exc_code` 放入 `%rax`，传给 handler。
>   * 从 `KERN_VEC_BASE + 8*exc_code` 取 handler 地址，`pc` 跳过去。
> * Step 4：IRET + popTrapFrame
>
>   * IRET 只在内核态合法，用户态执行会触发 `EXC_INS`。
>   * `popTrapFrame()` 从内核栈弹出：old_rsp, fault_pc, old_stat, ZF/SF/OF, old_mode；
>   * 恢复 `pc = fault_pc`, `mode = old_mode`, `stat = old_stat`, `cc`；
>   * 清空 `pending_exc`，回到用户态继续跑。
> * 可以文字举个例：
>
>   * “比如用户执行 SYS：
>     → `pending_exc = EXC_SYS_MOVREG`
>     → handleException 进入 syscall handler
>     → handler 修改寄存器/栈后 IRET
>     → popTrapFrame 恢复到 user pc = 下一条指令。”

---

### Slide 6 Prompt——六种异常 demo 总览（INS/ADR/ARITH/HALT/SYS/INTR）

> 主题：6 段小程序验证 6 种异常处理
> 布局：用 **2×3 的六宫格**，每格对应一种异常 demo。讲的时候我会切到 JSON 日志，这一页是“导航”。
>
> ① 非法指令 EXC_INS
>
> * 触发方式：
>
>   * user 写一个非法 icode/ifun，或在用户态直接执行 IRET 等特权指令。
> * 行为：
>
>   * `fetch/decode_execute` 检测非法 → `raiseException(EXC_INS)`；
>   * 尾部进入非法指令 handler。
> * handler：
>
>   * 记录错误；设置退出状态；结束程序或返回统一收尾点。
> * 日志关注：
>
>   * `EXC` 从 NONE→INS；`MODE` USER→KERNEL；PC 跳到 INS handler。
>
> ② 地址异常 EXC_ADR
>
> * 触发方式：
>
>   * 用户访问 kernel 地址或越界地址。
> * 行为：
>
>   * `readByte/writeByte` 发现 `canAccessAddress=false` → `raiseException(EXC_ADR)`；
>   * 尾部由 handleException 接管。
> * handler：
>
>   * 相当于“段错误”，设定 `STAT = ADR` 之类的终止码。
> * 日志关注：
>
>   * 出错指令附近的 `MEM` 和 `PC`，以及 `EXC=ADR`, `MODE` 切换。
>
> ③ 算术异常 EXC_ARITH
>
> * 触发方式：
>
>   * 设计一个 OPQ 产生有符号溢出（OF=1），例如两个大正数相加。
> * 行为：
>
>   * ALU 设置 OF，并在需要时 `raiseException(EXC_ARITH)`。
> * handler：
>
>   * 记录溢出，可以选择直接终止，或把错误信息写入寄存器。
> * 日志关注：
>
>   * 导致溢出的那条 OPQ 的 `CC`（OF=1），以及随后进入 ARITH handler 的过程。
>
> ④ HALT（正常停止，由内核统一收尾）
>
> * 触发方式：
>
>   * 一段正常的用户程序最后执行 HALT。
> * 行为：
>
>   * `decode_execute` 将 `stat` 设为 HLT；
>   * 让内核/外层统一决定这是“正常退出”。
> * handler/收尾：
>
>   * 可以视为“One last frame”：dump 完整内存 & 状态。
> * 日志关注：
>
>   * 最后一条 INST 为 HALT，`STAT` 从 AOK→HLT。
>
> ⑤ 两类 Syscall：EXC_SYS_*（寄存器修改 + 返回地址修改）
>
> * 触发方式：
>
>   * user 使用 `SYS ifun=0` / `SYS ifun=1`。
> * Syscall 1（EXC_SYS_MOVREG）：
>
>   * handler 把“当天汇报日期”等信息写入某个寄存器（如 `%rax`），再 IRET。
>   * 日志看：`MODE` 切换一次，返回后 `REG["rax"]` 变为预期日期。
> * Syscall 2（EXC_SYSRET）：
>
>   * handler 直接修改 trap frame 中保存的返回地址，做类似 longjmp 的 trick；
>   * IRET 后，用户态 `PC` 跳到了你指定的新位置。
>   * 日志看：栈内容变化、IRET 之后 PC 不回原下一条，而跳到别处。
>
> ⑥ 中断 EXC_INTR（占位 handler）
>
> * 触发方式：
>
>   * 一个测试程序显式触发 `EXC_INTR`（模拟软件中断）。
> * 行为：
>
>   * 完整走一遍 handleException 机制，但当前版本的 handler“几乎什么都不做”，立即 IRET。
> * 意义：
>
>   * 把中断路径的架子搭起来，为未来 timer interrupt + 调度器预留 hook。
> * 日志关注：
>
>   * 一次快速的 USER→KERNEL→USER 往返，`PC/MODE/EXC` 短暂变化后恢复。
>
> 页脚提示一句：
>
> * “这一页是 6 个异常 demo 的索引，讲解时会切换到 JSON 日志现场走几遍 ECF 流程。”

---

### Slide 7 Prompt——Cache 结构参数与读写策略 + 统计量

> 主题：Cache 的结构参数与读写策略
> 布局：上：结构参数；中：读/写策略；下：统计量字段。
>
> 上：结构参数
>
> * 标题：`结构参数：direct-mapped 与 2-way`
> * 要点：
>
>   * 模拟 L1 Data Cache：
>
>     * Block size：**8 Bytes**；
>     * Set 数：**16 sets**。
>   * 两种结构：
>
>     * direct-mapped：每组 1 line；
>     * 2-way set associative：每组 2 line，配合 LRU。
>   * line 字段：`tag` / `valid` / `dirty` / （2-way 时）`last_used`。
>
> 中：读写策略
>
> * 标题：`读写策略：write-back + write-allocate`
> * 要点：
>
>   * 所有内存访问统一走 `readByte/writeByte`，中间先访问 cache，再访问 `mem`。
>   * 读：
>
>     * 命中：直接从 line 中读。
>     * 未命中：从 `mem` 读一整个 block 到 cache，再返回。
>   * 写：
>
>     * 使用 **write-allocate + write-back**：
>
>       * 写命中：只改 cache，`dirty=1`；
>       * 写未命中：先 load 一块到 cache，再写，并标记 dirty；
>       * 淘汰 dirty 行时才写回到 `mem`。
>   * 替换：
>
>     * direct-mapped：不选择，只有一个 line；
>     * 2-way：根据 `last_used` 做 LRU 选择。
>
> 下：统计量
>
> * 标题：`统计量：为局部性实验提供数据`
> * 要点：
>
>   * 在 JSON 的 `"CACHE"` 字段中记录：
>
>     * `block_size`, `num_sets`, `enabled`；
>     * `read_hits` / `read_misses`；
>     * `write_hits` / `write_misses`；
>     * `write_backs`。
>   * 示例 JSON 片段（简化）：
>
>     ```json
>     "CACHE": {
>       "enabled": true,
>       "block_size": 8,
>       "num_sets": 16,
>       "read_hits":   62064,
>       "read_misses": 1,
>       "write_hits":  153,
>       "write_misses":22,
>       "write_backs": 22
>     }
>     ```
>   * 说明：
>
>     * 后面的 4 个 demo（time_good/time_bad/space_good/space_bad）就是通过比较这些统计量，来验证程序局部性和 2-way 优化的效果。

---

### Slide 8 Prompt——4 个 Cache demo：局部性验证 + 2-way 优化验证

> 主题：四个 Cache demo：程序局部性验证 + 2-way 优化验证
> 布局：上块：时间局部性；下块：空间局部性。每块含程序结构 + direct-mapped 行为 + 2-way 行为 + 总结。
>
> 上块【时间局部性：time_good vs time_bad】
>
> * 标题：`时间局部性：time_good vs time_bad`
> * 程序结构（伪 C）：
>
>   * time_good：
>
>     ```c
>     for (k = 0; k < R; k++) sum += a[0];
>     for (k = 0; k < R; k++) sum += a[16];
>     ```
>   * time_bad：
>
>     ```c
>     for (k = 0; k < R; k++) {
>         sum += a[0];
>         sum += a[16];
>     }
>     ```
> * 意图：
>
>   * `a[0]` 和 `a[16]` 在 direct-mapped 下落在同一 set。
>   * time_good：分段访问 → 每段时间只访问一个块，时间局部性好。
>   * time_bad：每次循环都交替访问两个冲突块，冲突 miss 多。
> * 行为对比（表格简述）：
>
>   * direct-mapped：
>
>     * time_good：`read_misses` 主要为 compulsory miss。
>     * time_bad：`read_misses` 明显增加（冲突 miss）。
>   * 2-way：
>
>     * time_good：变化不大；
>     * time_bad：因为一个 set 有两个 line，两个块可以共存，`read_misses` 大幅下降。
> * 小结：
>
>   > 这组 demo 验证了：
>   >
>   > * 好的时间局部性可以让 direct-mapped cache 表现很好；
>   > * 当两个块打架时，2-way 组相联能明显缓解冲突 miss。
>
> 下块【空间局部性：space_good vs space_bad】
>
> * 标题：`空间局部性：space_good vs space_bad`
> * 程序结构（伪 C）：
>
>   * space_good：
>
>     ```c
>     for (i = 0; i < N; i++)
>         sum += dense[i];   // 连续访问
>     ```
>   * space_bad：
>
>     ```c
>     for (i = 0; i < N; i++)
>         sum += sparse[i * 16]; // 8 个元素跨 8 个 block，同一 set thrash
>     ```
> * 意图：
>
>   * space_good：一个 cache line 的 8 个字节都在短时间被用到 → 空间局部性好。
>   * space_bad：8 个需要的数据分布在 8 个 block，但映射到同一 set，工作集远大于关联度。
> * 行为对比：
>
>   * space_good：
>
>     * direct-mapped & 2-way 下，`read_misses` 都接近 0，只剩少量 compulsory。
>   * space_bad：
>
>     * 即使改成 2-way，8 个块抢 2 个坑 → `read_misses` 仍然很多，产生严重 thrashing。
> * 小结：
>
>   > 这组 demo 验证了：
>   >
>   > * 好的空间局部性几乎可以“喂饱”任何结构合理的 cache；
>   > * 当工作集大小远大于 cache 的关联度时，2-way 也救不了 thrashing。
>   >
>   > 四个 demo 一起构成了一个“小型局部性实验平台”，用实测数据把第 6 章的局部性和 cache 行为具象化。

---

### Slide 9 Prompt——Linker：动机 & 三个功能点

> 主题：User Reloc Linker：动机 & 功能一一对应
> 布局：左列写“动机”，右列写“功能 1/2/3”，形成一一对应。
>
> 左列【动机】
>
> * 标题：`动机：从硬编码地址到 0 基址 + 重定位`
> * 要点：
>
>   * 没有 linker 时：
>
>     * user `.ys` 里需要写 `.pos 0x2000`，硬编码 text/data 的物理地址；
>     * 一旦调整 `USER_MEM_BASE` 或内存布局，汇编都要改。
>   * 目标：
>
>     * user 程序只关心逻辑地址，从 0 开始写：
>
>       * code：`.pos 0`；
>       * data：`.pos 0x40` 等。
>     * CPU 只关心：用户区起始地址是 `0x2000`；
>     * 中间由一个小工具完成：**逻辑地址 → 用户空间物理地址**。
>   * 顺手引入 alignment 思想：
>
>     * 自动根据 text 段长度，把 data 段对齐到 8B 边界放在 text 之后。
>   * 本质：
>
>     > 做一个极简的、专用的 Reloc Linker：
>     > 把“符号 + 段布局 + 地址映射”这套第 7 章的理念缩小到 Y86 world。
>
> 右列【功能】
>
> * 标题：`功能：解析 → 段布局与对齐 → 重定位生成 yo`
> * 功能 1：解析“需要重定位的地址”（伪重定位表）
>
>   * 读入 `.yo` 的每一行：逻辑地址 + bytes + 注释。
>   * 从注释中解析：
>
>     * `.pos X (X > 0)`：确定 `data_logical_base`，划分 text/data。
>     * 指令和伪指令中出现的 label：
>
>       * `call/jXX label`
>       * `irmovq label, %rX`
>       * `mrmovq label(%rB), %rX` / `rmmovq %rX, label(%rB)`
>       * `.quad label`
>   * 区分：
>
>     * `$3 / $-8 / $0x10` 这种立即数 → 当作纯数字，不重定位；
>     * 其他标识符 → 当作 label，对应一个逻辑地址。
>   * 这一步相当于从 `.yo` 中自己抽出一张“简化版重定位表”。
> * 功能 2：text/data 基址设计 + alignment
>
>   * 逻辑地址划分：
>
>     * `< data_logical_base` → text 段；
>     * `>= data_logical_base` → data 段。
>   * 物理布局：
>
>     * text 基址：`TEXT_BASE = 0x2000`（命令行参数）。
>     * text 末尾：`text_end_phys = TEXT_BASE + max_text_addr + 1`。
>     * data 基址：`DATA_BASE = align_up(text_end_phys, ALIGN)`。
>   * 映射函数：
>
>     ```text
>     map_addr(a) =
>       a < data_logical_base ? TEXT_BASE + a
>                             : DATA_BASE + (a - data_logical_base)
>     ```
> * 功能 3：重定位并输出新的 user 可执行 yo
>
>   * 对每个“需要重定位的地址常数”：
>
>     * 从机器码的 8 字节 valC / `.quad` 中读出 `old_val`（逻辑地址）；
>     * 计算 `new_val = map_addr(old_val)`；
>     * 写回 8 字节小端。
>   * 对每一行的地址字段也用 `map_addr` 重新计算。
>   * 输出结果：
>
>     * text 段搬到 `[0x2000, ...)`；
>     * data 段紧跟 text 段之后，对齐到 8 字节；
>     * 所有 call/jmp/数据引用都指向新的物理地址。
> * 使用示例（页脚一行）：
>
>   ```bash
>   yas user.ys
>   ./linker_4_user 0x2000 8 < user.yo > user_reloc.yo
>   ./sim kernel.yo user_reloc.yo
>   ```

---

### Slide 10 Prompt——总结与展望：收获 · 反思 · 下一步

> 主题：总结与展望：从 Y86 模拟器到“小型系统实验平台”
> 布局：上半部分“收获与反思”，下半部分“展望”。
>
> 上半部分【收获与反思】
>
> * 标题：`收获与反思`
> * 收获：
>
>   * 在一个工程里把 CS:APP 三章对上了：
>
>     1. 第 8 章（ECF）：
>
>        * `mode/pending_exc/EXC_*` + SYS/IRET + trap frame + 统一异常向量表。
>     2. 第 6 章（Cache）：
>
>        * direct-mapped & 2-way cache，write-back/allocate；
>        * time/space good & bad demo，把局部性变成看得见的数字。
>     3. 第 7 章（Linking）：
>
>        * 一个专用 Reloc Linker：0 基址 user 程序 → 对齐好的物理 user 段。
>   * 借助 JSON 日志 + demo 程序：
>
>     * 每条指令的 `PC/MODE/EXC/REG/MEM/CACHE` 都可观测，
>     * 模拟器不仅能“跑程序”，还能用来做异常、局部性、重定位的实验。
>   * 工程上学到的：
>
>     * 分层：把权限检查和 cache 下沉到 read/write，把异常集中在 `pending_exc + handleException`，把重定位做在独立工具里。
> * 反思：
>
>   * 当前版本只有单进程，中断 `EXC_INTR` 的 handler 只是占位，没有做真正的调度。
>   * cache 只做了数据 cache，没有模拟指令 cache 或多级 cache。
>   * Reloc Linker 只支持单模块 user 程序，还有空间往“真正的链接器”方向扩展。
>
> 下半部分【展望：把中断架子用起来】
>
> * 标题：`展望：让中断和 ECF 架子支撑更大的 OS 实验`
> * 要点：
>
>   * 基于现有的 ECF & 中断框架，下一步可以尝试：
>
>     1. **调度器 + timer interrupt**：
>
>        * 用 `EXC_INTR` 模拟时钟中断；
>        * 在 handler 中选择下一个“进程”，切换上下文（pc/regs/cc/mode）；
>        * 让 JSON 日志展示“多个 user 程序轮流跑”的现象。
>     2. **进程与上下文切换实验**：
>
>        * 定义 PCB 保存一套用户上下文；
>        * 实现简单的 fork/exec 风格创建、保存和恢复。
>     3. **进一步的 cache / linking 实验**：
>
>        * 加一个 victim cache 来观察 space_bad 的改善；
>        * 扩展 Reloc Linker 支持多模块链接，尝试跨文件符号解析。
>   * 定位总结：
>
>     > “到目前为止，我的 PJ 不只是一个 Y86 模拟器实现，
>     > 也是一块可以观察 ECF、局部性、重定位行为的 **迷你系统实验平台**。
>     > 未来可以在这个平台上继续往‘操作系统’方向堆积更多实验。”
> * 页底：
>
>   * 居中写：`谢谢聆听，欢迎提问` ，配一个小芯片/终端图标。

---
