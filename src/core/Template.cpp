// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Template.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>

namespace bd {

// ---- AST ------------------------------------------------------------------------------------------------

struct StructureTemplate::Expr {
    enum class Kind { Number, Name, Unary, Binary } kind = Kind::Number;
    std::int64_t number = 0;
    std::string name; ///< Name; operator for Unary / Binary
    std::shared_ptr<Expr> a, b;
};

struct StructureTemplate::Statement {
    enum class Kind { Field, Skip, Align, If, Repeat } kind = Kind::Field;
    std::string type;   ///< u, s, le, sle, bool, bits, hex, bytes, ascii, bcd, tbcd
    unsigned bits = 0;  ///< fixed size of u/s/le types
    std::shared_ptr<Expr> size;   ///< bits(...), bytes(...), skip, align, repeat count, if condition
    std::shared_ptr<Expr> expect; ///< "== value"
    std::map<std::int64_t, std::string> names; ///< enum
    std::string name;
    std::vector<std::shared_ptr<Statement>> body, elseBody;
    int line = 0;
};

namespace {

using Expr = StructureTemplate::Expr;
using Statement = StructureTemplate::Statement;

struct Token {
    enum class Kind { End, Name, Number, String, Symbol } kind = Kind::End;
    std::string text;
    std::int64_t number = 0;
    int line = 0;
};

class ParseError : public std::runtime_error {
public:
    ParseError(int line, const std::string& msg) : std::runtime_error("line " + std::to_string(line) + ": " + msg) {}
};

std::vector<Token> tokenize(const std::string& s) {
    std::vector<Token> out;
    int line = 1;
    std::size_t i = 0;
    while (i < s.size()) {
        const char c = s[i];
        if (c == '\n') { ++line; ++i; continue; }
        if (std::isspace(static_cast<unsigned char>(c)) || c == ',' || c == ';') { ++i; continue; }
        if (c == '#') { while (i < s.size() && s[i] != '\n') ++i; continue; }
        Token t;
        t.line = line;
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            std::size_t j = i;
            while (j < s.size() && (std::isalnum(static_cast<unsigned char>(s[j])) || s[j] == '_' || s[j] == '.')) ++j;
            t.kind = Token::Kind::Name;
            t.text = s.substr(i, j - i);
            i = j;
        } else if (std::isdigit(static_cast<unsigned char>(c))) {
            std::size_t j = i;
            int base = 10;
            if (c == '0' && i + 1 < s.size() && (s[i + 1] == 'x' || s[i + 1] == 'X')) { base = 16; j += 2; }
            else if (c == '0' && i + 1 < s.size() && (s[i + 1] == 'b' || s[i + 1] == 'B')) { base = 2; j += 2; }
            const std::size_t start = j;
            while (j < s.size() && std::isxdigit(static_cast<unsigned char>(s[j]))) ++j;
            if (j == start) throw ParseError(line, "bad number");
            t.kind = Token::Kind::Number;
            try {
                t.number = static_cast<std::int64_t>(std::stoull(s.substr(start, j - start), nullptr, base));
            } catch (...) {
                throw ParseError(line, "bad number " + s.substr(i, j - i));
            }
            t.text = s.substr(i, j - i);
            i = j;
        } else if (c == '"') {
            std::size_t j = i + 1;
            while (j < s.size() && s[j] != '"' && s[j] != '\n') ++j;
            if (j >= s.size() || s[j] != '"') throw ParseError(line, "missing closing quote");
            t.kind = Token::Kind::String;
            t.text = s.substr(i + 1, j - i - 1);
            i = j + 1;
        } else {
            static const char* two[] = {"==", "!=", "<=", ">=", "<<", ">>", "&&", "||"};
            t.kind = Token::Kind::Symbol;
            t.text = std::string(1, c);
            for (const char* op : two) {
                if (s.compare(i, 2, op) == 0) { t.text = op; break; }
            }
            i += t.text.size();
        }
        out.push_back(t);
    }
    Token end;
    end.line = line;
    out.push_back(end);
    return out;
}

class Parser {
public:
    explicit Parser(std::vector<Token> t) : m_t(std::move(t)) {}

    std::vector<std::shared_ptr<Statement>> block(bool braced) {
        std::vector<std::shared_ptr<Statement>> out;
        while (true) {
            const Token& t = peek();
            if (t.kind == Token::Kind::End) {
                if (braced) throw ParseError(t.line, "missing }");
                return out;
            }
            if (t.kind == Token::Kind::Symbol && t.text == "}") {
                if (!braced) throw ParseError(t.line, "unexpected }");
                next();
                return out;
            }
            out.push_back(statement());
        }
    }

private:
    const Token& peek() const { return m_t[m_i]; }
    const Token& next() { return m_t[m_i++]; }
    bool isSym(const char* s) const { return peek().kind == Token::Kind::Symbol && peek().text == s; }
    void expect(const char* s) {
        if (!isSym(s)) throw ParseError(peek().line, std::string("expected ") + s);
        next();
    }
    std::string name(const char* what) {
        if (peek().kind != Token::Kind::Name) throw ParseError(peek().line, std::string("expected ") + what);
        return next().text;
    }

    std::shared_ptr<Statement> statement() {
        auto st = std::make_shared<Statement>();
        st->line = peek().line;
        const std::string word = name("a type, if or repeat");
        if (word == "if") {
            st->kind = Statement::Kind::If;
            expect("(");
            st->size = expr();
            expect(")");
            expect("{");
            st->body = block(true);
            if (peek().kind == Token::Kind::Name && peek().text == "else") {
                next();
                if (peek().kind == Token::Kind::Name && peek().text == "if") {
                    st->elseBody.push_back(statement());
                } else {
                    expect("{");
                    st->elseBody = block(true);
                }
            }
            return st;
        }
        if (word == "repeat") {
            st->kind = Statement::Kind::Repeat;
            expect("(");
            st->size = expr();
            expect(")");
            expect("{");
            st->body = block(true);
            return st;
        }
        if (word == "skip" || word == "align") {
            st->kind = word == "skip" ? Statement::Kind::Skip : Statement::Kind::Align;
            expect("(");
            st->size = expr();
            expect(")");
            return st;
        }
        // Field types
        if (word == "bool") {
            st->type = "u";
            st->bits = 1;
            st->name = "bool";
        } else if ((word[0] == 'u' || word[0] == 's') && word.size() > 1 &&
                   word.find_first_not_of("0123456789", 1) == std::string::npos) {
            st->type = word.substr(0, 1);
            st->bits = static_cast<unsigned>(std::stoul(word.substr(1)));
            if (st->bits < 1 || st->bits > 64) throw ParseError(st->line, word + ": 1 to 64 bits");
        } else if (word == "le16" || word == "le32" || word == "le64" || word == "sle16" || word == "sle32" || word == "sle64") {
            st->type = word[0] == 's' ? "sle" : "le";
            st->bits = static_cast<unsigned>(std::stoul(word.substr(word[0] == 's' ? 3 : 2)));
        } else if (word == "bits" || word == "hex" || word == "bytes" || word == "ascii" || word == "bcd" || word == "tbcd") {
            st->type = word;
            expect("(");
            st->size = expr();
            expect(")");
        } else {
            throw ParseError(st->line, "unknown type \"" + word + "\" (u8, s16, le32, bool, bits(n), hex(n), bytes(n), "
                                       "ascii(n), bcd(n), tbcd(n), skip(n), align(n), if, repeat)");
        }
        const bool isBool = st->name == "bool";
        st->name = name("a field name");
        if (isBool) st->type = "bool";
        if (isSym("==")) {
            next();
            st->expect = expr();
        }
        if (isSym("{")) { // enum
            next();
            while (!isSym("}")) {
                bool neg = false;
                if (isSym("-")) { next(); neg = true; }
                if (peek().kind != Token::Kind::Number) throw ParseError(peek().line, "expected a number in { value: name }");
                const std::int64_t v = next().number;
                expect(":");
                if (peek().kind != Token::Kind::String && peek().kind != Token::Kind::Name) {
                    throw ParseError(peek().line, "expected a name in { value: name }");
                }
                st->names[neg ? -v : v] = next().text;
            }
            next();
        }
        return st;
    }

    // Precedence climbing.
    static int prec(const std::string& op) {
        if (op == "||") return 1;
        if (op == "&&") return 2;
        if (op == "|") return 3;
        if (op == "^") return 4;
        if (op == "&") return 5;
        if (op == "==" || op == "!=") return 6;
        if (op == "<" || op == "<=" || op == ">" || op == ">=") return 7;
        if (op == "<<" || op == ">>") return 8;
        if (op == "+" || op == "-") return 9;
        if (op == "*" || op == "/" || op == "%") return 10;
        return 0;
    }
    std::shared_ptr<Expr> expr(int minPrec = 1) {
        auto lhs = unary();
        while (peek().kind == Token::Kind::Symbol && prec(peek().text) >= minPrec) {
            const std::string op = next().text;
            auto rhs = expr(prec(op) + 1);
            auto e = std::make_shared<Expr>();
            e->kind = Expr::Kind::Binary;
            e->name = op;
            e->a = lhs;
            e->b = rhs;
            lhs = e;
        }
        return lhs;
    }
    std::shared_ptr<Expr> unary() {
        if (isSym("-") || isSym("!") || isSym("~")) {
            auto e = std::make_shared<Expr>();
            e->kind = Expr::Kind::Unary;
            e->name = next().text;
            e->a = unary();
            return e;
        }
        if (isSym("(")) {
            next();
            auto e = expr();
            expect(")");
            return e;
        }
        auto e = std::make_shared<Expr>();
        if (peek().kind == Token::Kind::Number) {
            e->number = next().number;
            return e;
        }
        if (peek().kind == Token::Kind::Name) {
            e->kind = Expr::Kind::Name;
            e->name = next().text;
            return e;
        }
        throw ParseError(peek().line, "expected a number, a field name or (");
    }

    std::vector<Token> m_t;
    std::size_t m_i = 0;
};

struct Context {
    Context(std::uint64_t bits, const std::function<std::uint64_t(std::uint64_t, unsigned)>& reader)
        : rowBits(bits), read(reader) {}
    std::uint64_t rowBits;
    const std::function<std::uint64_t(std::uint64_t, unsigned)>& read;
    std::uint64_t pos = 0;
    std::map<std::string, std::int64_t> values;
    std::vector<TemplateField> out;
    std::string suffix; ///< [i] inside repeat
    bool stop = false;
};

std::int64_t eval(const Expr& e, Context& c) {
    switch (e.kind) {
    case Expr::Kind::Number: return e.number;
    case Expr::Kind::Name: {
        if (e.name == "remaining") return static_cast<std::int64_t>(c.rowBits > c.pos ? c.rowBits - c.pos : 0);
        if (e.name == "pos") return static_cast<std::int64_t>(c.pos);
        auto it = c.values.find(e.name + c.suffix);
        if (it == c.values.end()) it = c.values.find(e.name);
        if (it == c.values.end()) throw std::runtime_error("unknown field " + e.name);
        return it->second;
    }
    case Expr::Kind::Unary: {
        const std::int64_t v = eval(*e.a, c);
        return e.name == "-" ? -v : e.name == "!" ? !v : ~v;
    }
    case Expr::Kind::Binary: {
        const std::int64_t a = eval(*e.a, c);
        if (e.name == "&&") return a && eval(*e.b, c);
        if (e.name == "||") return a || eval(*e.b, c);
        const std::int64_t b = eval(*e.b, c);
        const std::string& op = e.name;
        if (op == "+") return a + b;
        if (op == "-") return a - b;
        if (op == "*") return a * b;
        if (op == "/") return b ? a / b : 0;
        if (op == "%") return b ? a % b : 0;
        if (op == "&") return a & b;
        if (op == "|") return a | b;
        if (op == "^") return a ^ b;
        if (op == "<<") return b >= 0 && b < 64 ? a << b : 0;
        if (op == ">>") return b >= 0 && b < 64 ? a >> b : 0;
        if (op == "==") return a == b;
        if (op == "!=") return a != b;
        if (op == "<") return a < b;
        if (op == "<=") return a <= b;
        if (op == ">") return a > b;
        if (op == ">=") return a >= b;
        return 0;
    }
    }
    return 0;
}

std::string hexOf(std::uint64_t v, unsigned bits) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%0*llX", static_cast<int>((bits + 3) / 4), static_cast<unsigned long long>(v));
    return buf;
}

void run(const std::vector<std::shared_ptr<Statement>>& list, Context& c);

void field(const Statement& st, Context& c) {
    std::uint64_t len = st.bits;
    std::uint64_t digitCount = 0;
    if (st.size) {
        const std::int64_t n = eval(*st.size, c);
        if (n < 0) throw std::runtime_error(st.name + ": negative size");
        const std::uint64_t u = static_cast<std::uint64_t>(n);
        // bcd(n): n digits of 4 bits; tbcd(n): whole bytes, low nibble first, odd counts end with a filler nibble.
        len = st.type == "bytes" || st.type == "ascii" ? u * 8 : st.type == "bcd" ? u * 4 : st.type == "tbcd" ? (u + 1) / 2 * 8 : u;
        digitCount = u;
    }
    TemplateField f;
    f.name = st.name + c.suffix;
    f.offset = c.pos;
    f.length = len;
    if (c.pos + len > c.rowBits) {
        f.value = "past the end of the row";
        f.length = c.rowBits > c.pos ? c.rowBits - c.pos : 0;
        f.problem = true;
        c.out.push_back(f);
        c.stop = true;
        return;
    }
    std::int64_t numeric = 0;
    bool hasNumber = false;
    const std::string& t = st.type;
    if (t == "u" || t == "s" || t == "bool") {
        std::uint64_t v = c.read(c.pos, static_cast<unsigned>(len));
        numeric = static_cast<std::int64_t>(v);
        if (t == "s" && len < 64 && ((v >> (len - 1)) & 1)) numeric = static_cast<std::int64_t>(v | (~std::uint64_t{0} << len));
        hasNumber = true;
        f.value = t == "bool" ? (v ? "true" : "false") : std::to_string(numeric);
    } else if (t == "le" || t == "sle") {
        std::uint64_t v = 0;
        for (unsigned k = 0; k < len / 8; ++k) v |= c.read(c.pos + 8 * k, 8) << (8 * k);
        numeric = static_cast<std::int64_t>(v);
        if (t == "sle" && len < 64 && ((v >> (len - 1)) & 1)) numeric = static_cast<std::int64_t>(v | (~std::uint64_t{0} << len));
        hasNumber = true;
        f.value = std::to_string(numeric);
    } else if (t == "bits") {
        for (std::uint64_t k = 0; k < len && k < 256; ++k) f.value += c.read(c.pos + k, 1) ? '1' : '0';
        if (len > 256) f.value += "...";
        if (len <= 64) { numeric = static_cast<std::int64_t>(c.read(c.pos, static_cast<unsigned>(len))); hasNumber = true; }
    } else if (t == "hex" || t == "bytes") {
        if (len <= 64 && len > 0) {
            numeric = static_cast<std::int64_t>(c.read(c.pos, static_cast<unsigned>(len)));
            hasNumber = true;
        }
        if (t == "hex" && len <= 64) {
            f.value = len ? hexOf(static_cast<std::uint64_t>(numeric), static_cast<unsigned>(len)) : "";
        } else {
            static const char* digits = "0123456789ABCDEF";
            const std::uint64_t nibbles = (len + 3) / 4;
            for (std::uint64_t k = 0; k < nibbles && k < 128; ++k) {
                const unsigned w = static_cast<unsigned>(std::min<std::uint64_t>(4, len - 4 * k));
                const unsigned nib = static_cast<unsigned>(c.read(c.pos + 4 * k, w) << (4 - w));
                if (t == "bytes" && k && k % 2 == 0) f.value += ' ';
                f.value += digits[nib & 15];
            }
            if (nibbles > 128) f.value += " ...";
        }
    } else if (t == "ascii") {
        for (std::uint64_t k = 0; k < len / 8 && k < 256; ++k) {
            const auto ch = static_cast<unsigned char>(c.read(c.pos + 8 * k, 8));
            if (ch == 0) break;
            f.value += (ch >= 0x20 && ch < 0x7F) ? static_cast<char>(ch) : '.';
        }
    } else if (t == "bcd" || t == "tbcd") {
        const std::uint64_t digits = digitCount;
        for (std::uint64_t k = 0; k < digits; ++k) {
            std::uint64_t idx = k;
            if (t == "tbcd") idx = k ^ 1; // TBCD: low nibble first in each byte
            const unsigned d = static_cast<unsigned>(c.read(c.pos + 4 * idx, 4));
            if (t == "tbcd" && d == 0xF) break; // filler
            f.value += d < 10 ? static_cast<char>('0' + d) : "ABCDEF"[d - 10];
            if (d >= 10 && t == "bcd") f.problem = true;
        }
        hasNumber = false;
    }
    if (hasNumber) {
        c.values[f.name] = numeric;
        if (c.suffix.empty() == false) c.values[st.name] = numeric; // latest element also by its plain name
        if (const auto it = st.names.find(numeric); it != st.names.end()) f.value += " (" + it->second + ")";
    }
    if (st.expect) {
        const std::int64_t want = eval(*st.expect, c);
        if (!hasNumber || numeric != want) {
            f.problem = true;
            f.value += "  (expected " + (t == "hex" || t == "bytes" ? hexOf(static_cast<std::uint64_t>(want), static_cast<unsigned>(len)) : std::to_string(want)) + ")";
        }
    }
    c.pos += len;
    c.out.push_back(std::move(f));
}

void run(const std::vector<std::shared_ptr<Statement>>& list, Context& c) {
    for (const auto& sp : list) {
        if (c.stop) return;
        const Statement& st = *sp;
        try {
            switch (st.kind) {
            case Statement::Kind::Field: field(st, c); break;
            case Statement::Kind::Skip: {
                const std::int64_t n = eval(*st.size, c);
                c.pos += n > 0 ? static_cast<std::uint64_t>(n) : 0;
                break;
            }
            case Statement::Kind::Align: {
                const std::int64_t n = eval(*st.size, c);
                if (n > 0) c.pos = (c.pos + static_cast<std::uint64_t>(n) - 1) / static_cast<std::uint64_t>(n) * static_cast<std::uint64_t>(n);
                break;
            }
            case Statement::Kind::If:
                run(eval(*st.size, c) ? st.body : st.elseBody, c);
                break;
            case Statement::Kind::Repeat: {
                const std::int64_t n = std::min<std::int64_t>(eval(*st.size, c), 100000);
                const std::string outer = c.suffix;
                for (std::int64_t i = 0; i < n && !c.stop; ++i) {
                    c.suffix = outer + "[" + std::to_string(i) + "]";
                    run(st.body, c);
                }
                c.suffix = outer;
                break;
            }
            }
        } catch (const std::runtime_error& e) {
            TemplateField f;
            f.name = st.name.empty() ? "error" : st.name + c.suffix;
            f.offset = c.pos;
            f.value = "line " + std::to_string(st.line) + ": " + e.what();
            f.problem = true;
            c.out.push_back(f);
            c.stop = true;
        }
    }
}

} // namespace

bool StructureTemplate::parse(const std::string& text, std::string* error) {
    try {
        Parser p(tokenize(text));
        m_statements = p.block(false);
        return true;
    } catch (const std::exception& e) {
        if (error) *error = e.what();
        m_statements.clear();
        return false;
    }
}

std::vector<TemplateField> StructureTemplate::decode(
    std::uint64_t rowBits, const std::function<std::uint64_t(std::uint64_t, unsigned)>& readBits) const {
    Context c{rowBits, readBits};
    run(m_statements, c);
    return std::move(c.out);
}

} // namespace bd
