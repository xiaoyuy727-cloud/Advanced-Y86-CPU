# include <bits/stdc++.h>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <cctype>
#include <iomanip>
#include <map>
#include <stdexcept>

using namespace std;

static string trim(const string &s) {
    size_t i = 0, j = s.size();
    while (i < j && isspace(static_cast<unsigned char>(s[i]))) ++i;
    while (j > i && isspace(static_cast<unsigned char>(s[j - 1]))) --j;
    return s.substr(i, j - i);
}

static vector<string> split_ws(const string &s) {
    vector<string> res;
    string cur;
    for (char c : s) {
        if (isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) {
                res.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) res.push_back(cur);
    return res;
}

static string strip_trailing_comma(string s) {
    while (!s.empty() && (s.back() == ',' || isspace(static_cast<unsigned char>(s.back())))) {
        s.pop_back();
    }
    return s;
}

// 判定一个 token 是否像“纯数字/立即数”，用于区分 label
static bool is_number_like(string s) {
    s = strip_trailing_comma(trim(s));
    if (s.empty()) return false;
    if (s[0] == '$') return true;
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) return true;
    if (s[0] == '+' || s[0] == '-') return true;
    if (isdigit(static_cast<unsigned char>(s[0]))) return true;
    return false;
}

// 解析 .yo hex 字段成字节
static vector<uint8_t> parse_hex_bytes(const string &hexPart) {
    string hex;
    for (char c : hexPart) {
        if (isxdigit(static_cast<unsigned char>(c))) hex.push_back(c);
    }
    vector<uint8_t> v;
    if (hex.size() % 2 != 0) {
        hex.pop_back(); // 防御
    }
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        string b = hex.substr(i, 2);
        uint8_t x = static_cast<uint8_t>(strtol(b.c_str(), nullptr, 16));
        v.push_back(x);
    }
    return v;
}

// 把字节转成 "30 f4 00 ..." 形式
static string bytes_to_hex(const vector<uint8_t> &bytes) {
    if (bytes.empty()) return "";
    ostringstream oss;
    oss << hex << nouppercase;
    for (size_t i = 0; i < bytes.size(); ++i) {
        oss << setw(2) << setfill('0') << static_cast<int>(bytes[i]);
        if (i + 1 < bytes.size()) oss << ' ';
    }
    return oss.str();
}

// 解析注释部分，提取指令 + 操作数
// 返回 (has_op, tokens)，tokens[0] = 小写 op，后面是原始操作数字符串
static pair<bool, vector<string>> parse_asm_op_and_args(const string &asm_text) {
    string t = trim(asm_text);
    if (t.empty()) return {false, {}};

    vector<string> tokens = split_ws(t);
    if (tokens.empty()) return {false, {}};

    size_t idx = 0;
    while (idx < tokens.size() && !tokens[idx].empty() && tokens[idx].back() == ':') {
        ++idx; // 跳过 label:
    }
    if (idx >= tokens.size()) return {false, {}};

    vector<string> res;
    string op = tokens[idx];
    for (char &c : op) c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    res.push_back(op);

    for (size_t i = idx + 1; i < tokens.size(); ++i) {
        res.push_back(tokens[i]);
    }
    return {true, res};
}

struct YoLine {
    bool is_data_line = false;   // 是否是 "addr: ..." 形式的行
    long long addr = 0;          // 原始逻辑地址（.yo 左边的地址）
    vector<uint8_t> bytes;       // 该行的机器码字节
    string asmPart;              // '|' 右边的注释（可能为空）
    string originalLine;         // 原始整行，用于无法解析时直接输出
};

int main(int argc, char **argv) {
    ios::sync_with_stdio(false);
    cin.tie(nullptr);

    if (argc < 2 || argc > 3) {
        cerr << "Usage: " << argv[0] << " <text_base> [align]\n";
        cerr << "Example: " << argv[0] << " 0x2000 8 < user.yo > user_reloc.yo\n";
        return 1;
    }

    long long TEXT_BASE = 0;
    try {
        string s = argv[1];
        size_t pos = 0;
        TEXT_BASE = stoll(s, &pos, 0); // 自动识别 0x 前缀
        if (pos != s.size()) throw invalid_argument("trailing");
    } catch (...) {
        cerr << "Invalid text_base: " << argv[1] << "\n";
        return 1;
    }

    long long ALIGN = 8; // 默认 8 字节对齐
    if (argc == 3) {
        try {
            string s = argv[2];
            size_t pos = 0;
            ALIGN = stoll(s, &pos, 0);
            if (pos != s.size() || ALIGN <= 0) throw invalid_argument("bad align");
        } catch (...) {
            cerr << "Invalid align: " << argv[2] << "\n";
            return 1;
        }
    }

    // 读取所有行，顺便找 data 逻辑起始地址（根据 .pos 指令）
    vector<YoLine> lines;
    long long data_logical_base = -1; // 未找到时为 -1

    string line;
    while (getline(cin, line)) {
        YoLine yl;
        yl.originalLine = line;

        auto colonPos = line.find(':');
        if (colonPos == string::npos) {
            lines.push_back(yl); // 非 .yo 数据行
            continue;
        }

        string addressPart = trim(line.substr(0, colonPos));
        string rest = line.substr(colonPos + 1);

        long long addr = 0;
        bool addr_ok = true;
        try {
            addr = stoll(addressPart, nullptr, 0);
        } catch (...) {
            addr_ok = false;
        }
        if (!addr_ok) {
            lines.push_back(yl);
            continue;
        }

        string hexPart, asmPart;
        auto barPos = rest.find('|');
        if (barPos == string::npos) {
            hexPart = rest;
            asmPart = "";
        } else {
            hexPart = rest.substr(0, barPos);
            asmPart = rest.substr(barPos + 1);
        }
        hexPart = trim(hexPart);
        asmPart = trim(asmPart);

        yl.is_data_line = true;
        yl.addr = addr;
        yl.bytes = parse_hex_bytes(hexPart);
        yl.asmPart = asmPart;

        // 利用 .pos 指令推断 data 逻辑起始地址
        auto parsed = parse_asm_op_and_args(asmPart);
        bool hasOp = parsed.first;
        const vector<string> &opArgs = parsed.second;
        if (hasOp && !opArgs.empty()) {
            string op = opArgs[0];
            if (op == ".pos") {
                if (opArgs.size() >= 2) {
                    string arg = strip_trailing_comma(opArgs[1]);
                    if (!arg.empty() && is_number_like(arg)) {
                        try {
                            long long v = stoll(arg, nullptr, 0);
                            if (v > 0 && (data_logical_base == -1 || v < data_logical_base)) {
                                data_logical_base = v;
                            }
                        } catch (...) {
                            // ignore
                        }
                    }
                }
            }
        }

        lines.push_back(yl);
    }

    // 第二遍：统计 text 区的最大地址，用来计算 DATA_BASE
    long long max_text_addr = -1;
    bool has_any_byte = false;
    bool has_data_byte = false;

    for (const auto &yl : lines) {
        if (!yl.is_data_line) continue;
        const auto &bytes = yl.bytes;
        long long base_addr = yl.addr;
        for (size_t i = 0; i < bytes.size(); ++i) {
            has_any_byte = true;
            long long a = base_addr + static_cast<long long>(i);
            if (data_logical_base != -1 && a >= data_logical_base) {
                has_data_byte = true;
            } else {
                if (a > max_text_addr) max_text_addr = a;
            }
        }
    }

    // 如果没有 .pos 标记 data，或者没有 data 字节，则退化为“整段平移”
    if (data_logical_base == -1 || !has_data_byte) {
        data_logical_base = -1; // 整段视为 text
    }

    long long DATA_BASE = 0;
    if (data_logical_base != -1 && max_text_addr >= 0) {
        long long text_end_phys = TEXT_BASE + max_text_addr + 1; // text 从 0 开始时，这是 text 末尾后一字节
        long long align_mask = ALIGN - 1;
        DATA_BASE = (text_end_phys + align_mask) & ~align_mask;
    }

    // 地址映射函数：逻辑addr -> 物理addr
    auto map_addr = [&](long long old_addr) -> long long {
        if (data_logical_base != -1 && old_addr >= data_logical_base) {
            long long offset = old_addr - data_logical_base;
            return DATA_BASE + offset;
        } else {
            return TEXT_BASE + old_addr;
        }
    };

    // 第三遍：对每一行做重定位并输出
    for (const auto &yl_orig : lines) {
        if (!yl_orig.is_data_line) {
            cout << yl_orig.originalLine << '\n';
            continue;
        }

        YoLine yl = yl_orig; // 拷贝一份以便修改 bytes

        auto parsed = parse_asm_op_and_args(yl.asmPart);
        bool hasOp = parsed.first;
        const vector<string> &opArgs = parsed.second;

        auto get_arg = [&](size_t i) -> string {
            if (!hasOp) return string();
            if (i + 1 >= opArgs.size()) return string();
            return strip_trailing_comma(opArgs[1 + i]);
        };

        auto patch_valC = [&](size_t off) {
            if (off + 8 > yl.bytes.size()) return;
            unsigned long long oldv = 0;
            for (int i = 0; i < 8; ++i) {
                oldv |= static_cast<unsigned long long>(yl.bytes[off + i]) << (8 * i);
            }
            long long old_addr = static_cast<long long>(oldv);
            long long new_addr = map_addr(old_addr);
            unsigned long long neu = static_cast<unsigned long long>(new_addr);
            for (int i = 0; i < 8; ++i) {
                yl.bytes[off + i] = static_cast<uint8_t>((neu >> (8 * i)) & 0xFFu);
            }
        };

        if (hasOp && !yl.bytes.empty()) {
            string op = opArgs[0]; // 已经是小写

            // 1) call / jXX label
            if ((op == "call" || (!op.empty() && op[0] == 'j')) && yl.bytes.size() >= 1 + 8) {
                string target = get_arg(0);
                if (!target.empty() && !is_number_like(target)) {
                    patch_valC(1); // valC 从 offset=1 起
                }
            }
            // 2) irmovq V, rB
            else if (op == "irmovq" && yl.bytes.size() >= 2 + 8) {
                string imm = get_arg(0);
                if (!imm.empty() && !is_number_like(imm)) {
                    patch_valC(2);
                }
            }
            // 3) mrmovq D(rB), rA  或  rmmovq rA, D(rB)
            else if ((op == "mrmovq" || op == "rmmovq") && yl.bytes.size() >= 2 + 8) {
                string memop;
                if (op == "mrmovq") {
                    memop = get_arg(0); // 第一个操作数是内存
                } else { // rmmovq
                    memop = get_arg(1); // 第二个操作数是内存
                }
                if (!memop.empty()) {
                    size_t p = memop.find('(');
                    string disp = (p == string::npos) ? memop : memop.substr(0, p);
                    disp = trim(disp);
                    if (!disp.empty() && !is_number_like(disp)) {
                        patch_valC(2);
                    }
                }
            }
            // 4) .quad label
            else if (op == ".quad" && yl.bytes.size() >= 8) {
                string v = get_arg(0);
                if (!v.empty() && !is_number_like(v)) {
                    patch_valC(0);
                }
            }
            // 其它指令不需要 relocation
        }

        long long newAddr = map_addr(yl.addr);

        ostringstream addrss;
        addrss << "0x" << hex << nouppercase << newAddr;

        string hexOut = bytes_to_hex(yl.bytes);

        cout << addrss.str() << ":";
        if (!hexOut.empty()) {
            cout << ' ' << hexOut;
        }
        if (!yl.asmPart.empty()) {
            cout << " | " << yl.asmPart;
        }
        cout << '\n';
    }

    return 0;
}
