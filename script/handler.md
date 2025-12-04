//handler设计脚本

//思路：我打算设计三种异常类型：
//1 arith，算术溢出，这种的反应是直接输出“溢出报错信息”然后退出程序。
//2中断，收到中断信号（这个想办法怎么在yo文件中模拟），输出自己碰到中断信号，退出。
//3 systemcall，通过call号执行两个：write写出到控制台和movreg向寄存器写数。


先给的是 EXC_ARITH 溢出异常的 handler，语义就是：
从 trap 栈帧里 popq 出 exc_code / old_mode / old_cc / old_pc
把它们写入内存 KERR_INFO（地址 0x0070）：
[0] = exc_code
[8] = old_pc
[16] = old_mode
然后 halt 停机。

        // 真正的 EXC_ARITH 处理函数：输出信息 + 记录 + 停机
        inline void handle_exc_arith(CPU &cpu, Mem &mem, const TrapFrame &tf) {
            // 1. 控制台输出“溢出报错信息”
            std::cerr << "[EXC_ARITH] 算术溢出异常："
                      << "pc=0x" << std::hex << tf.old_pc << std::dec
                      << ", mode=" << (tf.old_mode == MODE_USER ? "USER" : "KERNEL")
                    << "\n";

            // 2. 写入内存中的错误信息区域
            record_error_arith(mem, tf);

            // 3. 退出程序（模拟 halt）
            cpu.halted = true;
        }

        

