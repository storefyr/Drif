// Drif: GLSL ES 1.00-subset — del 1: lexer + parser + compileShader.
#include "shader.hpp"

#include <cctype>
#include <cstring>
#include <stdexcept>

namespace drif {

struct InterpError { std::string msg; };
struct ReturnSignal { Value v; };
struct DiscardSignal {};

namespace {

struct Tok {
    enum T { END, IDENT, NUM, OP } t;
    std::string s;
};

struct Lexer {
    std::string src;
    std::vector<Tok> toks;

    explicit Lexer(std::string s) : src(std::move(s)) {
        std::string joined;
        joined.reserve(src.size());
        for (size_t i = 0; i < src.size(); ++i) {
            if (src[i] == '\\' && i + 1 < src.size() && src[i + 1] == '\n') { ++i; continue; }
            joined += src[i];
        }
        src = std::move(joined);
        lex();
    }

    static bool isIdStart(char c) { return std::isalpha((unsigned char)c) || c == '_'; }
    static bool isIdChar(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

    void lex() {
        size_t i = 0;
        const std::string &s = src;
        while (i < s.size()) {
            char c = s[i];
            if (std::isspace((unsigned char)c)) { ++i; continue; }
            if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
                while (i < s.size() && s[i] != '\n') ++i;
                continue;
            }
            if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
                i += 2;
                while (i + 1 < s.size() && !(s[i] == '*' && s[i + 1] == '/')) ++i;
                i = (i + 1 < s.size()) ? i + 2 : s.size();
                continue;
            }
            if (c == '#') {
                while (i < s.size() && s[i] != '\n') ++i;
                continue;
            }
            if (isIdStart(c)) {
                size_t j = i;
                while (j < s.size() && isIdChar(s[j])) ++j;
                toks.push_back({Tok::IDENT, s.substr(i, j - i)});
                i = j;
                continue;
            }
            if (std::isdigit((unsigned char)c) ||
                (c == '.' && i + 1 < s.size() && std::isdigit((unsigned char)s[i + 1]))) {
                size_t j = i;
                bool isFloat = false;
                if (c == '0' && j + 1 < s.size() && (s[j + 1] == 'x' || s[j + 1] == 'X')) {
                    j += 2;
                    while (j < s.size() && std::isxdigit((unsigned char)s[j])) ++j;
                    toks.push_back({Tok::NUM, s.substr(i, j - i) + "i"});
                    i = j;
                    continue;
                }
                while (j < s.size() && (std::isdigit((unsigned char)s[j]) || s[j] == '.')) {
                    if (s[j] == '.') isFloat = true;
                    ++j;
                }
                if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
                    isFloat = true;
                    ++j;
                    if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
                    while (j < s.size() && std::isdigit((unsigned char)s[j])) ++j;
                }
                if (j < s.size() && (s[j] == 'f' || s[j] == 'F')) { isFloat = true; ++j; }
                if (j < s.size() && (s[j] == 'u' || s[j] == 'U')) ++j;
                std::string text = s.substr(i, j - i);
                toks.push_back({Tok::NUM, isFloat ? text : text + "i"});
                i = j;
                continue;
            }
            static const char *ops2[] = {"++", "--", "+=", "-=", "*=", "/=", "%=", "==", "!=",
                                         "<=", ">=", "&&", "||", "<<", ">>", "&=", "|=", "^=", nullptr};
            bool matched = false;
            for (int k = 0; ops2[k]; ++k)
                if (s.compare(i, 2, ops2[k]) == 0) { toks.push_back({Tok::OP, ops2[k]}); i += 2; matched = true; break; }
            if (!matched) {
                toks.push_back({Tok::OP, std::string(1, c)});
                ++i;
            }
        }
        toks.push_back({Tok::END, ""});
    }
};

struct Parser {
    std::vector<Tok> toks;
    size_t p = 0;
    std::string err;

    explicit Parser(std::vector<Tok> t) : toks(std::move(t)) {}

    const Tok &peek(int off = 0) const { return toks[std::min(p + (size_t)off, toks.size() - 1)]; }
    const Tok &next() { return toks[p < toks.size() - 1 ? p++ : p]; }
    bool atEnd() const { return peek().t == Tok::END; }
    bool accept(const std::string &op) {
        if (peek().t == Tok::OP && peek().s == op) { ++p; return true; }
        return false;
    }
    bool expect(const std::string &op) {
        if (accept(op)) return true;
        err = "forventede '" + op + "', fik '" + peek().s + "'";
        return false;
    }
    bool isIdent(const char *kw) const { return peek().t == Tok::IDENT && peek().s == kw; }
    bool acceptIdent(const char *kw) {
        if (isIdent(kw)) { ++p; return true; }
        return false;
    }

    static bool isType(const std::string &s) {
        static const char *types[] = {"void", "bool", "int", "float", "vec2", "vec3", "vec4",
                                      "bvec2", "bvec3", "bvec4", "ivec2", "ivec3", "ivec4",
                                      "mat2", "mat3", "mat4", "sampler2D", "samplerCube", nullptr};
        for (int i = 0; types[i]; ++i)
            if (s == types[i]) return true;
        return false;
    }
    static bool isQualifier(const std::string &s) {
        static const char *q[] = {"const", "uniform", "varying", "attribute", "highp", "mediump",
                                  "lowp", "in", "out", "inout", nullptr};
        for (int i = 0; q[i]; ++i)
            if (s == q[i]) return true;
        return false;
    }

    std::unique_ptr<ShaderAST> parse() {
        auto ast = std::make_unique<ShaderAST>();
        while (!atEnd()) {
            if (!parseGlobal(*ast)) return nullptr;
        }
        for (auto &f : ast->funcs)
            if (f.name == "main") ast->mainFn = &f;
        return ast;
    }

    bool parseGlobal(ShaderAST &ast) {
        std::string qual;
        while (peek().t == Tok::IDENT && isQualifier(peek().s)) {
            if (!qual.empty()) qual += " ";
            qual += next().s;
        }
        if (acceptIdent("precision")) {
            if (peek().t != Tok::IDENT) { err = "precision: forventede præcision"; return false; }
            next();
            if (peek().t != Tok::IDENT || !isType(peek().s)) { err = "precision: forventede type"; return false; }
            next();
            return expect(";");
        }
        if (peek().t != Tok::IDENT || !isType(peek().s)) {
            err = "forventede type eller kvalifikator, fik '" + peek().s + "'";
            return false;
        }
        std::string type = next().s;
        while (true) {
        if (peek().t != Tok::IDENT) { err = "forventede navn, fik '" + peek().s + "'"; return false; }
        std::string name = next().s;
        if (accept("(")) {
            FuncDef f;
            f.retType = type;
            f.name = name;
            while (!accept(")")) {
                while (peek().t == Tok::IDENT && isQualifier(peek().s)) next();
                if (peek().t != Tok::IDENT || !isType(peek().s)) { err = "param: forventede type"; return false; }
                std::string pt = next().s;
                if (peek().t != Tok::IDENT) { err = "param: forventede navn"; return false; }
                std::string pn = next().s;
                f.params.push_back({pt, pn});
                accept(",");
            }
            auto body = parseBlock();
            if (!body) return false;
            f.body = std::move(body);
            ast.funcs.push_back(std::move(f));
            return true;
        }
            std::string vn = name;
            int arrSize = 0;
            if (accept("[")) {
                if (peek().t != Tok::NUM) { err = "array: forventede størrelse"; return false; }
                std::string num = next().s;
                if (!num.empty() && num.back() == 'i') num.pop_back();
                arrSize = std::stoi(num);
                if (!expect("]")) return false;
            }
            ShaderAST::GlobalDecl gd;
            gd.qual = qual; gd.type = type; gd.name = vn; gd.arraySize = arrSize;
            ast.globals.push_back(gd);
            if (accept("=")) {
                auto e = parseExpr();
                if (!e) return false;
            }
            if (accept(",")) continue;
            return expect(";");
        }
    }

    std::unique_ptr<Stmt> parseBlock() {
        if (!expect("{")) return nullptr;
        auto s = std::make_unique<Stmt>(Stmt::BLOCK);
        while (!accept("}")) {
            if (atEnd()) { err = "ufærdig blok"; return nullptr; }
            auto st = parseStmt();
            if (!st) return nullptr;
            s->stmts.push_back(std::move(st));
        }
        return s;
    }

    std::unique_ptr<Stmt> parseStmt() {
        if (peek().t == Tok::OP && peek().s == "{") return parseBlock();
        if (acceptIdent("if")) {
            if (!expect("(")) return nullptr;
            auto cond = parseExpr();
            if (!cond || !expect(")")) return nullptr;
            auto body = parseStmt();
            if (!body) return nullptr;
            auto s = std::make_unique<Stmt>(Stmt::IF);
            s->cond = std::move(cond);
            s->body = std::move(body);
            if (acceptIdent("else")) {
                auto e = parseStmt();
                if (!e) return nullptr;
                s->elseBody = std::move(e);
            }
            return s;
        }
        if (acceptIdent("for")) {
            if (!expect("(")) return nullptr;
            auto s = std::make_unique<Stmt>(Stmt::FOR);
            if (!accept(";")) {
                if (peek().t == Tok::IDENT && (isType(peek().s) || isQualifier(peek().s))) {
                    auto d = parseDeclStmt();
                    if (!d) return nullptr;
                    s->stmts.push_back(std::move(d)); // init-deklaration i stmts[0]
                } else {
                    s->init = parseExpr();
                    if (!s->init || !expect(";")) return nullptr;
                }
            }
            if (!accept(";")) {
                s->cond = parseExpr();
                if (!s->cond || !expect(";")) return nullptr;
            }
            if (!accept(")")) {
                s->incr = parseExpr();
                if (!s->incr || !expect(")")) return nullptr;
            }
            auto body = parseStmt();
            if (!body) return nullptr;
            s->body = std::move(body);
            return s;
        }
        if (acceptIdent("while")) {
            if (!expect("(")) return nullptr;
            auto cond = parseExpr();
            if (!cond || !expect(")")) return nullptr;
            auto body = parseStmt();
            if (!body) return nullptr;
            auto s = std::make_unique<Stmt>(Stmt::WHILE);
            s->cond = std::move(cond);
            s->body = std::move(body);
            return s;
        }
        if (acceptIdent("return")) {
            auto s = std::make_unique<Stmt>(Stmt::RETURN);
            if (!accept(";")) {
                s->init = parseExpr();
                if (!s->init || !expect(";")) return nullptr;
            }
            return s;
        }
        if (acceptIdent("discard")) {
            if (!expect(";")) return nullptr;
            return std::make_unique<Stmt>(Stmt::DISCARD);
        }
        if (acceptIdent("break")) {
            if (!expect(";")) return nullptr;
            auto s = std::make_unique<Stmt>(Stmt::EMPTY);
            s->declName = "break";
            return s;
        }
        if (acceptIdent("continue")) {
            if (!expect(";")) return nullptr;
            auto s = std::make_unique<Stmt>(Stmt::EMPTY);
            s->declName = "continue";
            return s;
        }
        if (peek().t == Tok::IDENT && (isType(peek().s) || isQualifier(peek().s))) return parseDeclStmt();
        if (accept(";")) return std::make_unique<Stmt>(Stmt::EMPTY);
        auto e = parseExpr();
        if (!e || !expect(";")) return nullptr;
        auto s = std::make_unique<Stmt>(Stmt::EXPR);
        s->init = std::move(e);
        return s;
    }

    std::unique_ptr<Stmt> parseDeclStmt() {
        while (peek().t == Tok::IDENT && isQualifier(peek().s)) next();
        if (peek().t != Tok::IDENT || !isType(peek().s)) { err = "deklaration: forventede type"; return nullptr; }
        std::string type = next().s;
        auto s = std::make_unique<Stmt>(Stmt::DECL);
        s->declType = type;
        if (peek().t != Tok::IDENT) { err = "deklaration: forventede navn"; return nullptr; }
        s->declName = next().s;
        if (accept("[")) {
            if (peek().t != Tok::NUM) { err = "array: forventede størrelse"; return nullptr; }
            std::string num = next().s;
            if (!num.empty() && num.back() == 'i') num.pop_back();
            s->declArray = std::stoi(num);
            if (!expect("]")) return nullptr;
        }
        if (accept("=")) {
            s->init = parseExpr();
            if (!s->init) return nullptr;
        }
        if (!expect(";")) return nullptr;
        return s;
    }

    std::unique_ptr<Expr> parseExpr() { return parseAssign(); }

    std::unique_ptr<Expr> parseAssign() {
        auto lhs = parseTernary();
        if (!lhs) return nullptr;
        if (peek().t == Tok::OP &&
            (peek().s == "=" || peek().s == "+=" || peek().s == "-=" || peek().s == "*=" ||
             peek().s == "/=" || peek().s == "%=")) {
            std::string op = next().s;
            auto rhs = parseAssign();
            if (!rhs) return nullptr;
            auto e = std::make_unique<Expr>(Expr::ASSIGN);
            e->op = op;
            e->args.push_back(std::move(lhs));
            e->args.push_back(std::move(rhs));
            return e;
        }
        return lhs;
    }

    std::unique_ptr<Expr> parseTernary() {
        auto c = parseLogicOr();
        if (!c) return nullptr;
        if (accept("?")) {
            auto a = parseExpr();
            if (!a || !expect(":")) return nullptr;
            auto b = parseAssign();
            if (!b) return nullptr;
            auto e = std::make_unique<Expr>(Expr::TERNARY);
            e->args.push_back(std::move(c));
            e->args.push_back(std::move(a));
            e->args.push_back(std::move(b));
            return e;
        }
        return c;
    }

    std::unique_ptr<Expr> parseLogicOr() {
        auto l = parseLogicAnd();
        if (!l) return nullptr;
        while (peek().t == Tok::OP && peek().s == "||") {
            next();
            auto r = parseLogicAnd();
            if (!r) return nullptr;
            auto e = std::make_unique<Expr>(Expr::BIN);
            e->op = "||";
            e->args.push_back(std::move(l));
            e->args.push_back(std::move(r));
            l = std::move(e);
        }
        return l;
    }

    std::unique_ptr<Expr> parseLogicAnd() {
        auto l = parseEquality();
        if (!l) return nullptr;
        while (peek().t == Tok::OP && peek().s == "&&") {
            next();
            auto r = parseEquality();
            if (!r) return nullptr;
            auto e = std::make_unique<Expr>(Expr::BIN);
            e->op = "&&";
            e->args.push_back(std::move(l));
            e->args.push_back(std::move(r));
            l = std::move(e);
        }
        return l;
    }

    std::unique_ptr<Expr> parseEquality() {
        auto l = parseRelational();
        if (!l) return nullptr;
        while (peek().t == Tok::OP && (peek().s == "==" || peek().s == "!=")) {
            std::string op = next().s;
            auto r = parseRelational();
            if (!r) return nullptr;
            auto e = std::make_unique<Expr>(Expr::BIN);
            e->op = op;
            e->args.push_back(std::move(l));
            e->args.push_back(std::move(r));
            l = std::move(e);
        }
        return l;
    }

    std::unique_ptr<Expr> parseRelational() {
        auto l = parseAdditive();
        if (!l) return nullptr;
        while (peek().t == Tok::OP &&
               (peek().s == "<" || peek().s == ">" || peek().s == "<=" || peek().s == ">=")) {
            std::string op = next().s;
            auto r = parseAdditive();
            if (!r) return nullptr;
            auto e = std::make_unique<Expr>(Expr::BIN);
            e->op = op;
            e->args.push_back(std::move(l));
            e->args.push_back(std::move(r));
            l = std::move(e);
        }
        return l;
    }

    std::unique_ptr<Expr> parseAdditive() {
        auto l = parseMult();
        if (!l) return nullptr;
        while (peek().t == Tok::OP && (peek().s == "+" || peek().s == "-")) {
            std::string op = next().s;
            auto r = parseMult();
            if (!r) return nullptr;
            auto e = std::make_unique<Expr>(Expr::BIN);
            e->op = op;
            e->args.push_back(std::move(l));
            e->args.push_back(std::move(r));
            l = std::move(e);
        }
        return l;
    }

    std::unique_ptr<Expr> parseMult() {
        auto l = parseUnary();
        if (!l) return nullptr;
        while (peek().t == Tok::OP && (peek().s == "*" || peek().s == "/" || peek().s == "%")) {
            std::string op = next().s;
            auto r = parseUnary();
            if (!r) return nullptr;
            auto e = std::make_unique<Expr>(Expr::BIN);
            e->op = op;
            e->args.push_back(std::move(l));
            e->args.push_back(std::move(r));
            l = std::move(e);
        }
        return l;
    }

    std::unique_ptr<Expr> parseUnary() {
        if (peek().t == Tok::OP && (peek().s == "-" || peek().s == "+" || peek().s == "!" || peek().s == "~")) {
            std::string op = next().s;
            auto a = parseUnary();
            if (!a) return nullptr;
            auto e = std::make_unique<Expr>(Expr::UN);
            e->op = op;
            e->args.push_back(std::move(a));
            return e;
        }
        if (peek().t == Tok::OP && (peek().s == "++" || peek().s == "--")) {
            std::string op = next().s;
            auto a = parseUnary();
            if (!a) return nullptr;
            auto e = std::make_unique<Expr>(Expr::ASSIGN);
            e->op = op;
            e->args.push_back(std::move(a));
            e->args.push_back(nullptr);
            return e;
        }
        return parsePostfix();
    }

    std::unique_ptr<Expr> parsePostfix() {
        auto e = parsePrimary();
        if (!e) return nullptr;
        while (true) {
            if (peek().t == Tok::OP && peek().s == "(") {
                next();
                auto call = std::make_unique<Expr>(Expr::CALL);
                if (e->k != Expr::VAR) { err = "kald af ikke-navn"; return nullptr; }
                call->name = e->name;
                while (!accept(")")) {
                    auto a = parseAssign();
                    if (!a) return nullptr;
                    call->args.push_back(std::move(a));
                    accept(",");
                }
                e = std::move(call);
            } else if (peek().t == Tok::OP && peek().s == "[") {
                next();
                auto idx = parseExpr();
                if (!idx || !expect("]")) return nullptr;
                auto ie = std::make_unique<Expr>(Expr::INDEX);
                ie->args.push_back(std::move(e));
                ie->args.push_back(std::move(idx));
                e = std::move(ie);
            } else if (peek().t == Tok::OP && peek().s == ".") {
                next();
                if (peek().t != Tok::IDENT) { err = "swizzle: forventede felt"; return nullptr; }
                auto sw = std::make_unique<Expr>(Expr::SWIZZLE);
                sw->op = next().s;
                sw->args.push_back(std::move(e));
                e = std::move(sw);
            } else if (peek().t == Tok::OP && (peek().s == "++" || peek().s == "--")) {
                std::string op = next().s;
                auto a = std::make_unique<Expr>(Expr::ASSIGN);
                a->op = op + "post";
                a->args.push_back(std::move(e));
                a->args.push_back(nullptr);
                e = std::move(a);
            } else break;
        }
        return e;
    }

    std::unique_ptr<Expr> parsePrimary() {
        if (peek().t == Tok::NUM) {
            std::string s = next().s;
            auto e = std::make_unique<Expr>(Expr::NUM);
            bool isFloat = !s.empty() && s.back() == 'f';
            std::string num = s;
            if (isFloat) num.pop_back();
            else if (!num.empty() && num.back() == 'i') num.pop_back();
            if (isFloat || num.find('.') != std::string::npos || num.find('e') != std::string::npos ||
                num.find('E') != std::string::npos) {
                e->lit = Value::makeFloat(std::stof(num));
            } else if (num.size() > 2 && num[0] == '0' && (num[1] == 'x' || num[1] == 'X')) {
                e->lit = Value::makeInt((int)std::stoul(num, nullptr, 16));
            } else {
                e->lit = Value::makeInt(std::stoi(num));
            }
            return e;
        }
        if (peek().t == Tok::OP && peek().s == "(") {
            next();
            auto e = parseExpr();
            if (!e || !expect(")")) return nullptr;
            return e;
        }
        if (peek().t == Tok::IDENT) {
            std::string name = next().s;
            if (isType(name)) {
                if (!expect("(")) return nullptr;
                auto c = std::make_unique<Expr>(Expr::CONSTRUCT);
                c->name = name;
                while (!accept(")")) {
                    auto a = parseAssign();
                    if (!a) return nullptr;
                    c->args.push_back(std::move(a));
                    accept(",");
                }
                return c;
            }
            auto e = std::make_unique<Expr>(Expr::VAR);
            e->name = name;
            return e;
        }
        err = "forventede udtryk, fik '" + peek().s + "'";
        return nullptr;
    }
};

} // namespace

bool compileShader(const std::string &src, bool isVertex, ShaderAST &out, std::string &err) {
    (void)isVertex;
    Lexer lx(src);
    Parser ps(std::move(lx.toks));
    auto ast = ps.parse();
    if (!ast) {
        err = "GLSL parse-fejl: " + (ps.err.empty() ? std::string("ukendt") : ps.err);
        return false;
    }
    if (!ast->mainFn) {
        err = "GLSL: ingen main()";
        return false;
    }
    out = std::move(*ast);
    return true;
}

} // namespace drif
// Drif: GLSL ES 1.00-subset — del 2: fortolker + link + kørsel.
// (samles med del 1 til shader.cpp af byggesystemet nej — af os, nu)
#include "shader.hpp"

#include <cmath>
#include <cstring>

namespace drif {

namespace {

float toF(const Value &v) {
    switch (v.t) {
    case Value::FLOAT: return v.f;
    case Value::INT: return (float)v.i;
    case Value::BOOL: return v.b ? 1.f : 0.f;
    default: return v.comp(0);
    }
}
int toI(const Value &v) {
    switch (v.t) {
    case Value::INT: return v.i;
    case Value::FLOAT: return (int)v.f;
    case Value::BOOL: return v.b ? 1 : 0;
    default: return (int)v.comp(0);
    }
}
bool toB(const Value &v) {
    switch (v.t) {
    case Value::BOOL: return v.b;
    case Value::INT: return v.i != 0;
    case Value::FLOAT: return v.f != 0.f;
    default: return v.comp(0) != 0.f;
    }
}

// isVecT/isMatT/matN/vecT ligger inline i shader.hpp

Value splatOrVec(Value::T t, const float *comps, int n) {
    Value v;
    v.t = t;
    if (n == 1 && t != Value::FLOAT && t != Value::INT && t != Value::BOOL) {
        for (int i = 0; i < v.arity(); ++i) v.c[(size_t)i] = comps[0];
    } else {
        for (int i = 0; i < v.arity() && i < n; ++i) v.c[(size_t)i] = comps ? comps[i] : 0.f;
    }
    return v;
}

Value binOp(const std::string &op, const Value &a, const Value &b) {
    bool isCmp = (op == "<" || op == ">" || op == "<=" || op == ">=" || op == "==" || op == "!=");
    bool isLogic = (op == "&&" || op == "||");
    if (isLogic) {
        bool x = toB(a), y = toB(b);
        return Value::makeBool(op == "&&" ? (x && y) : (x || y));
    }
    if (isCmp) {
        float x = toF(a), y = toF(b);
        bool r = false;
        if (op == "<") r = x < y;
        else if (op == ">") r = x > y;
        else if (op == "<=") r = x <= y;
        else if (op == ">=") r = x >= y;
        else if (op == "==") r = x == y;
        else r = x != y;
        return Value::makeBool(r);
    }
    if (isMatT(a.t) && isVecT(b.t)) {
        int n = matN(a.t);
        Value r;
        r.t = vecTof(n);
        for (int row = 0; row < n; ++row) {
            float s = 0;
            for (int col = 0; col < n; ++col) s += a.m[(size_t)(col * n + row)] * b.c[(size_t)col];
            r.c[(size_t)row] = s;
        }
        return r;
    }
    if (isVecT(a.t) && isMatT(b.t)) {
        int n = matN(b.t);
        Value r;
        r.t = vecTof(n);
        for (int col = 0; col < n; ++col) {
            float s = 0;
            for (int row = 0; row < n; ++row) s += a.c[(size_t)row] * b.m[(size_t)(col * n + row)];
            r.c[(size_t)col] = s;
        }
        return r;
    }
    if (isMatT(a.t) && isMatT(b.t)) {
        int n = matN(a.t);
        Value r;
        r.t = a.t;
        r.m.assign((size_t)(n * n), 0.f);
        for (int c = 0; c < n; ++c)
            for (int row = 0; row < n; ++row) {
                float s = 0;
                for (int k = 0; k < n; ++k) s += a.m[(size_t)(k * n + row)] * b.m[(size_t)(c * n + k)];
                r.m[(size_t)(c * n + row)] = s;
            }
        return r;
    }
    bool intPath = (a.t == Value::INT && b.t == Value::INT) &&
                   (op == "+" || op == "-" || op == "*" || op == "/" || op == "%" ||
                    op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>");
    if (intPath) {
        int x = toI(a), y = toI(b);
        int r = 0;
        if (op == "+") r = x + y;
        else if (op == "-") r = x - y;
        else if (op == "*") r = x * y;
        else if (op == "/") r = y != 0 ? x / y : 0;
        else if (op == "%") r = y != 0 ? x % y : 0;
        else if (op == "&") r = x & y;
        else if (op == "|") r = x | y;
        else if (op == "^") r = x ^ y;
        else if (op == "<<") r = x << (y & 31);
        else r = x >> (y & 31);
        return Value::makeInt(r);
    }
    if (isVecT(a.t) || isVecT(b.t)) {
        Value::T vt = isVecT(a.t) ? a.t : b.t;
        int n = vt == Value::VEC2 ? 2 : (vt == Value::VEC3 ? 3 : 4);
        Value r;
        r.t = vt;
        for (int i = 0; i < n; ++i) {
            float x = isVecT(a.t) ? a.c[(size_t)i] : toF(a);
            float y = isVecT(b.t) ? b.c[(size_t)i] : toF(b);
            float z = 0;
            if (op == "+") z = x + y;
            else if (op == "-") z = x - y;
            else if (op == "*") z = x * y;
            else if (op == "/") z = y != 0.f ? x / y : 0.f;
            r.c[(size_t)i] = z;
        }
        return r;
    }
    float x = toF(a), y = toF(b), z = 0;
    if (op == "+") z = x + y;
    else if (op == "-") z = x - y;
    else if (op == "*") z = x * y;
    else if (op == "/") z = y != 0.f ? x / y : 0.f;
    else z = x;
    return Value::makeFloat(z);
}

std::vector<float> flatten(const Value &v) {
    std::vector<float> out;
    if (isVecT(v.t)) {
        for (int i = 0; i < v.arity(); ++i) out.push_back(v.c[(size_t)i]);
    } else if (isMatT(v.t)) {
        for (float x : v.m) out.push_back(x);
    } else if (v.t == Value::BOOL) {
        out.push_back(v.b ? 1.f : 0.f);
    } else {
        out.push_back(toF(v));
    }
    return out;
}

Value construct(const std::string &type, const std::vector<Value> &args) {
    std::vector<float> comps;
    for (auto &a : args) {
        auto f = flatten(a);
        comps.insert(comps.end(), f.begin(), f.end());
    }
    if (type == "float") return Value::makeFloat(comps.empty() ? 0.f : comps[0]);
    if (type == "int") return Value::makeInt(comps.empty() ? 0 : (int)comps[0]);
    if (type == "bool") return Value::makeBool(!comps.empty() && comps[0] != 0.f);
    if (type == "vec2" || type == "vec3" || type == "vec4") {
        int n = type == "vec2" ? 2 : (type == "vec3" ? 3 : 4);
        return splatOrVec(vecTof(n), comps.data(), (int)comps.size());
    }
    if (type == "mat2" || type == "mat3" || type == "mat4") {
        int n = type == "mat2" ? 2 : (type == "mat3" ? 3 : 4);
        Value v;
        v.t = type == "mat2" ? Value::MAT2 : (type == "mat3" ? Value::MAT3 : Value::MAT4);
        v.m.assign((size_t)(n * n), 0.f);
        if (comps.size() == 1) {
            for (int i = 0; i < n; ++i) v.m[(size_t)(i * n + i)] = comps[0];
        } else {
            for (int i = 0; i < n * n && i < (int)comps.size(); ++i) v.m[(size_t)i] = comps[(size_t)i];
        }
        return v;
    }
    if (type == "sampler2D" || type == "samplerCube") {
        Value v;
        v.t = Value::SAMPLER;
        v.sampler = args.empty() ? 0 : toI(args[0]);
        return v;
    }
    throw InterpError{"ukendt konstruktør: " + type};
}

int swizzleIndex(char c, const char *set) {
    const char *p = std::strchr(set, c);
    return p ? (int)(p - set) : -1;
}

Value applySwizzle(const Value &base, const std::string &mask) {
    const char *set = "xyzw";
    if (mask.find_first_not_of("rgba") == std::string::npos) set = "rgba";
    else if (mask.find_first_not_of("stpq") == std::string::npos) set = "stpq";
    else if (mask.find_first_not_of("xyzw") != std::string::npos)
        throw InterpError{"ugyldig swizzle: ." + mask};
    int n = (int)mask.size();
    Value r;
    r.t = vecTof(n);
    for (int i = 0; i < n; ++i) {
        int idx = swizzleIndex(mask[(size_t)i], set);
        if (idx < 0) throw InterpError{"ugyldig swizzle-komponent"};
        r.c[(size_t)i] = base.comp(idx);
    }
    return r;
}

Value clampImpl(const Value &x, const Value &lo, const Value &hi) {
    if (isVecT(x.t)) {
        Value r = x;
        for (int i = 0; i < x.arity(); ++i) {
            float v = x.c[(size_t)i];
            float l = isVecT(lo.t) ? lo.c[(size_t)i] : toF(lo);
            float h = isVecT(hi.t) ? hi.c[(size_t)i] : toF(hi);
            r.c[(size_t)i] = v < l ? l : (v > h ? h : v);
        }
        return r;
    }
    float v = toF(x), l = toF(lo), h = toF(hi);
    return Value::makeFloat(v < l ? l : (v > h ? h : v));
}

Value callBuiltin(Interp &it, const std::string &name, std::vector<Value> &args) {
    auto unaryF = [&](float (*fn)(float)) -> Value {
        const Value &a = args[0];
        if (isVecT(a.t)) {
            Value r = a;
            for (int i = 0; i < a.arity(); ++i) r.c[(size_t)i] = fn(a.c[(size_t)i]);
            return r;
        }
        return Value::makeFloat(fn(toF(a)));
    };
    auto binaryF = [&](float (*fn)(float, float)) -> Value {
        const Value &a = args[0], &b = args[1];
        if (isVecT(a.t) || isVecT(b.t)) {
            Value::T vt = isVecT(a.t) ? a.t : b.t;
            int n = vt == Value::VEC2 ? 2 : (vt == Value::VEC3 ? 3 : 4);
            Value r;
            r.t = vt;
            for (int i = 0; i < n; ++i) {
                float x = isVecT(a.t) ? a.c[(size_t)i] : toF(a);
                float y = isVecT(b.t) ? b.c[(size_t)i] : toF(b);
                r.c[(size_t)i] = fn(x, y);
            }
            return r;
        }
        return Value::makeFloat(fn(toF(a), toF(b)));
    };
    if (name == "radians") return unaryF([](float x) { return x * 0.017453292519943295f; });
    if (name == "degrees") return unaryF([](float x) { return x * 57.29577951308232f; });
    if (name == "sin") return unaryF([](float x) { return std::sin(x); });
    if (name == "cos") return unaryF([](float x) { return std::cos(x); });
    if (name == "tan") return unaryF([](float x) { return std::tan(x); });
    if (name == "asin") return unaryF([](float x) { return std::asin(x); });
    if (name == "acos") return unaryF([](float x) { return std::acos(x); });
    if (name == "atan") {
        if (args.size() == 2) return binaryF([](float y, float x) { return std::atan2(y, x); });
        return unaryF([](float x) { return std::atan(x); });
    }
    if (name == "pow") return binaryF([](float x, float y) { return std::pow(x, y); });
    if (name == "exp") return unaryF([](float x) { return std::exp(x); });
    if (name == "exp2") return unaryF([](float x) { return std::exp2(x); });
    if (name == "log") return unaryF([](float x) { return std::log(x); });
    if (name == "log2") return unaryF([](float x) { return std::log2(x); });
    if (name == "sqrt") return unaryF([](float x) { return std::sqrt(x); });
    if (name == "inversesqrt") return unaryF([](float x) { return 1.f / std::sqrt(x); });
    if (name == "abs") return unaryF([](float x) { return std::fabs(x); });
    if (name == "sign") return unaryF([](float x) { return x > 0 ? 1.f : (x < 0 ? -1.f : 0.f); });
    if (name == "floor") return unaryF([](float x) { return std::floor(x); });
    if (name == "trunc") return unaryF([](float x) { return x >= 0 ? std::floor(x) : std::ceil(x); });
    if (name == "round") return unaryF([](float x) { return std::floor(x + 0.5f); });
    if (name == "ceil") return unaryF([](float x) { return std::ceil(x); });
    if (name == "fract") return unaryF([](float x) { return x - std::floor(x); });
    if (name == "mod") return binaryF([](float x, float y) { return y != 0 ? x - y * std::floor(x / y) : x; });
    if (name == "min") return binaryF([](float x, float y) { return x < y ? x : y; });
    if (name == "max") return binaryF([](float x, float y) { return x > y ? x : y; });
    if (name == "clamp") return clampImpl(args[0], args[1], args[2]);
    if (name == "length") {
        const Value &a = args[0];
        float s = 0;
        for (int i = 0; i < a.arity(); ++i) s += a.c[(size_t)i] * a.c[(size_t)i];
        return Value::makeFloat(std::sqrt(s));
    }
    if (name == "distance") {
        float s = 0;
        for (int i = 0; i < args[0].arity(); ++i) {
            float d = args[0].c[(size_t)i] - args[1].c[(size_t)i];
            s += d * d;
        }
        return Value::makeFloat(std::sqrt(s));
    }
    if (name == "dot") {
        float s = 0;
        int n = args[0].arity();
        for (int i = 0; i < n; ++i) s += args[0].c[(size_t)i] * args[1].c[(size_t)i];
        return Value::makeFloat(s);
    }
    if (name == "cross") {
        const Value &a = args[0], &b = args[1];
        return Value::makeVec(Value::VEC3,
                              a.c[1] * b.c[2] - a.c[2] * b.c[1],
                              a.c[2] * b.c[0] - a.c[0] * b.c[2],
                              a.c[0] * b.c[1] - a.c[1] * b.c[0]);
    }
    if (name == "normalize") {
        const Value &a = args[0];
        float s = 0;
        for (int i = 0; i < a.arity(); ++i) s += a.c[(size_t)i] * a.c[(size_t)i];
        s = std::sqrt(s);
        Value r = a;
        if (s > 0)
            for (int i = 0; i < a.arity(); ++i) r.c[(size_t)i] = a.c[(size_t)i] / s;
        return r;
    }
    if (name == "mix") {
        const Value &x = args[0], &y = args[1], &a = args[2];
        float av = toF(a);
        if (isVecT(x.t)) {
            Value r = x;
            for (int i = 0; i < x.arity(); ++i)
                r.c[(size_t)i] = x.c[(size_t)i] * (1.f - av) + y.c[(size_t)i] * av;
            return r;
        }
        float xf = toF(x), yf = toF(y);
        return Value::makeFloat(xf * (1.f - av) + yf * av);
    }
    if (name == "step") {
        const Value &e = args[0], &x = args[1];
        if (isVecT(x.t)) {
            Value r = x;
            for (int i = 0; i < x.arity(); ++i)
                r.c[(size_t)i] = x.c[(size_t)i] < toF(e) ? 0.f : 1.f;
            return r;
        }
        return Value::makeFloat(toF(x) < toF(e) ? 0.f : 1.f);
    }
    if (name == "smoothstep") {
        const Value &e0 = args[0], &e1 = args[1], &x = args[2];
        auto ss = [](float a, float b, float v) {
            float t = b != a ? (v - a) / (b - a) : 0.f;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            return t * t * (3.f - 2.f * t);
        };
        if (isVecT(x.t)) {
            Value r = x;
            for (int i = 0; i < x.arity(); ++i)
                r.c[(size_t)i] = ss(toF(e0), toF(e1), x.c[(size_t)i]);
            return r;
        }
        return Value::makeFloat(ss(toF(e0), toF(e1), toF(x)));
    }
    if (name == "faceforward") {
        const Value &n = args[0], &i = args[1];
        float d = 0;
        for (int k = 0; k < n.arity(); ++k) d += n.c[(size_t)k] * i.c[(size_t)k];
        if (d < 0) return n;
        Value r = n;
        for (int k = 0; k < n.arity(); ++k) r.c[(size_t)k] = -n.c[(size_t)k];
        return r;
    }
    if (name == "reflect") {
        const Value &i = args[0], &n = args[1];
        float d = 0;
        for (int k = 0; k < i.arity(); ++k) d += n.c[(size_t)k] * i.c[(size_t)k];
        Value r = i;
        for (int k = 0; k < i.arity(); ++k) r.c[(size_t)k] = i.c[(size_t)k] - 2.f * d * n.c[(size_t)k];
        return r;
    }
    if (name == "matrixCompMult") {
        const Value &a = args[0], &b = args[1];
        Value r = a;
        for (size_t i = 0; i < a.m.size(); ++i) r.m[i] = a.m[i] * b.m[i];
        return r;
    }
    if (name == "lessThan" || name == "lessThanEqual" || name == "greaterThan" ||
        name == "greaterThanEqual" || name == "equal" || name == "notEqual") {
        const Value &a = args[0], &b = args[1];
        int n = a.arity();
        Value r;
        r.t = Value::ARRAY;
        r.elemType = Value::BOOL;
        for (int i = 0; i < n; ++i) {
            float x = a.c[(size_t)i], y = b.c[(size_t)i];
            bool bv = false;
            if (name == "lessThan") bv = x < y;
            else if (name == "lessThanEqual") bv = x <= y;
            else if (name == "greaterThan") bv = x > y;
            else if (name == "greaterThanEqual") bv = x >= y;
            else if (name == "equal") bv = x == y;
            else bv = x != y;
            r.elems.push_back(Value::makeBool(bv));
        }
        return r;
    }
    if (name == "any" || name == "all" || name == "not") {
        const Value &a = args[0];
        bool r = name == "any" ? false : true;
        for (auto &e : a.elems) {
            bool bv = toB(e);
            if (name == "any") r = r || bv;
            else if (name == "all") r = r && bv;
            else r = !bv;
        }
        return Value::makeBool(r);
    }
    if (name == "texture2D" || name == "texture2DLod" || name == "textureCube") {
        int unit = args[0].sampler;
        float u = args[1].comp(0), v = args[1].comp(1);
        float lod = (name == "texture2DLod" && args.size() > 2) ? toF(args[2]) : 0.f;
        if (it.sampleTex) {
            Vec4 c = it.sampleTex(it.sampleCtx, unit, u, v, lod);
            return Value::makeVec(Value::VEC4, c.v[0], c.v[1], c.v[2], c.v[3]);
        }
        return Value::makeVec(Value::VEC4, 0, 0, 0, 1);
    }
    throw InterpError{"ukendt funktion: " + name};
}

bool isBuiltin(const std::string &n) {
    static const char *names[] = {
        "radians", "degrees", "sin", "cos", "tan", "asin", "acos", "atan", "pow", "exp", "exp2",
        "log", "log2", "sqrt", "inversesqrt", "abs", "sign", "floor", "trunc", "round", "ceil",
        "fract", "mod", "min", "max", "clamp", "mix", "step", "smoothstep", "length", "distance",
        "dot", "cross", "normalize", "faceforward", "reflect", "matrixCompMult", "lessThan",
        "lessThanEqual", "greaterThan", "greaterThanEqual", "equal", "notEqual", "any", "all",
        "not", "texture2D", "texture2DLod", "textureCube", nullptr};
    for (int i = 0; names[i]; ++i)
        if (n == names[i]) return true;
    return false;
}

Value eval(Interp &it, const Expr *e);
void exec(Interp &it, const Stmt *s);

Value *evalLValue(Interp &it, const Expr *e) {
    if (e->k == Expr::VAR) {
        Value *v = it.find(e->name);
        if (!v) throw InterpError{"udefineret variabel: " + e->name};
        return v;
    }
    if (e->k == Expr::INDEX) {
        Value *base = evalLValue(it, e->args[0].get());
        Value idx = eval(it, e->args[1].get());
        int i = toI(idx);
        if (base->t == Value::ARRAY) {
            if (i < 0 || i >= (int)base->elems.size()) throw InterpError{"array-indeks ude af range"};
            return &base->elems[(size_t)i];
        }
        throw InterpError{"indeks på ikke-array"};
    }
    throw InterpError{"ikke en lvalue"};
}

Value callUserFunc(Interp &it, FuncDef *f, std::vector<Value> &args) {
    if (it.callDepth > 64) throw InterpError{"for dyb rekursion"};
    ++it.callDepth;
    it.push();
    for (size_t i = 0; i < f->params.size() && i < args.size(); ++i)
        it.cur().vars[f->params[i].second] = args[i];
    Value ret;
    try {
        exec(it, f->body.get());
    } catch (ReturnSignal &r) {
        ret = r.v;
    }
    it.pop();
    --it.callDepth;
    return ret;
}

Value eval(Interp &it, const Expr *e) {
    switch (e->k) {
    case Expr::NUM:
        return e->lit;
    case Expr::VAR: {
        Value *v = it.find(e->name);
        if (!v) throw InterpError{"udefineret variabel: " + e->name};
        return *v;
    }
    case Expr::UN: {
        Value a = eval(it, e->args[0].get());
        if (e->op == "-") {
            if (isVecT(a.t)) {
                Value r = a;
                for (int i = 0; i < a.arity(); ++i) r.c[(size_t)i] = -a.c[(size_t)i];
                return r;
            }
            if (a.t == Value::INT) return Value::makeInt(-toI(a));
            return Value::makeFloat(-toF(a));
        }
        if (e->op == "!") return Value::makeBool(!toB(a));
        if (e->op == "~") return Value::makeInt(~toI(a));
        return a;
    }
    case Expr::BIN: {
        Value a = eval(it, e->args[0].get());
        Value b = eval(it, e->args[1].get());
        return binOp(e->op, a, b);
    }
    case Expr::TERNARY: {
        Value c = eval(it, e->args[0].get());
        return toB(c) ? eval(it, e->args[1].get()) : eval(it, e->args[2].get());
    }
    case Expr::CONSTRUCT: {
        std::vector<Value> args;
        for (auto &a : e->args) args.push_back(eval(it, a.get()));
        return construct(e->name, args);
    }
    case Expr::CALL: {
        std::vector<Value> args;
        for (auto &a : e->args) args.push_back(eval(it, a.get()));
        if (isBuiltin(e->name)) return callBuiltin(it, e->name, args);
        FuncDef *f = nullptr;
        if (it.stageAst)
            for (auto &cand : it.stageAst->funcs)
                if (cand.name == e->name) { f = &cand; break; }
        if (!f) throw InterpError{"ukendt funktion: " + e->name};
        return callUserFunc(it, f, args);
    }
    case Expr::INDEX: {
        Value base = eval(it, e->args[0].get());
        Value idx = eval(it, e->args[1].get());
        int i = toI(idx);
        if (base.t == Value::ARRAY) {
            if (i < 0 || i >= (int)base.elems.size()) throw InterpError{"array-indeks ude af range"};
            return base.elems[(size_t)i];
        }
        if (isVecT(base.t)) {
            if (i < 0 || i >= base.arity()) throw InterpError{"vektor-indeks ude af range"};
            return Value::makeFloat(base.c[(size_t)i]);
        }
        if (isMatT(base.t)) {
            int n = matN(base.t);
            if (i < 0 || i >= n) throw InterpError{"matrix-indeks ude af range"};
            Value col;
            col.t = vecTof(n);
            for (int row = 0; row < n; ++row) col.c[(size_t)row] = base.m[(size_t)(i * n + row)];
            return col;
        }
        throw InterpError{"kan ikke indeksere denne type"};
    }
    case Expr::SWIZZLE: {
        Value base = eval(it, e->args[0].get());
        return applySwizzle(base, e->op);
    }
    case Expr::ASSIGN: {
        const std::string &op = e->op;
        if (op == "++" || op == "--" || op == "++post" || op == "--post") {
            Value *lv = evalLValue(it, e->args[0].get());
            Value old = *lv;
            float d = (op == "++" || op == "++post") ? 1.f : -1.f;
            if (isVecT(old.t)) {
                for (int i = 0; i < old.arity(); ++i) lv->c[(size_t)i] += d;
            } else if (old.t == Value::INT) {
                lv->i += (int)d;
                lv->f = (float)lv->i;
            } else {
                lv->f += d;
            }
            return (op == "++post" || op == "--post") ? old : *lv;
        }
        const Expr *target = e->args[0].get();
        Value rhs = eval(it, e->args[1].get());
        if (target->k == Expr::SWIZZLE) {
            Value *base = evalLValue(it, target->args[0].get());
            const char *set = "xyzw";
            if (target->op.find_first_not_of("rgba") == std::string::npos) set = "rgba";
            else if (target->op.find_first_not_of("stpq") == std::string::npos) set = "stpq";
            for (size_t i = 0; i < target->op.size(); ++i) {
                int idx = swizzleIndex(target->op[i], set);
                float val = isVecT(rhs.t) ? rhs.c[i] : toF(rhs);
                if (idx >= 0 && idx < 4) base->c[(size_t)idx] = val;
            }
            return rhs;
        }
        Value *lv = evalLValue(it, target);
        Value val = rhs;
        if (op != "=") {
            std::string base = op.substr(0, op.size() - 1);
            val = binOp(base, *lv, rhs);
        }
        if (lv->t == Value::INT && val.t != Value::INT) *lv = Value::makeInt(toI(val));
        else if (lv->t == Value::FLOAT && val.t == Value::INT) *lv = Value::makeFloat(toF(val));
        else if (lv->t == Value::BOOL && val.t != Value::BOOL) *lv = Value::makeBool(toB(val));
        else *lv = val;
        return *lv;
    }
    }
    throw InterpError{"ukendt udtryk"};
}

void execBlock(Interp &it, const Stmt *s) {
    it.push();
    for (auto &st : s->stmts) exec(it, st.get());
    it.pop();
}

void exec(Interp &it, const Stmt *s) {
    switch (s->k) {
    case Stmt::EMPTY:
        if (s->declName == "break") throw InterpError{"__break__"};
        if (s->declName == "continue") throw InterpError{"__continue__"};
        return;
    case Stmt::BLOCK:
        execBlock(it, s);
        return;
    case Stmt::EXPR:
        eval(it, s->init.get());
        return;
    case Stmt::DECL: {
        Value v;
        if (s->declArray > 0) {
            v.t = Value::ARRAY;
            v.elemType = Value::FLOAT;
            v.elems.assign((size_t)s->declArray, Value::makeFloat(0));
        } else if (s->declType == "float") v = Value::makeFloat(0);
        else if (s->declType == "int") v = Value::makeInt(0);
        else if (s->declType == "bool") v = Value::makeBool(false);
        else if (s->declType == "vec2" || s->declType == "vec3" || s->declType == "vec4")
            v = splatOrVec(s->declType == "vec2" ? Value::VEC2 : (s->declType == "vec3" ? Value::VEC3 : Value::VEC4), nullptr, 0);
        else if (s->declType == "mat2" || s->declType == "mat3" || s->declType == "mat4") {
            int n = s->declType == "mat2" ? 2 : (s->declType == "mat3" ? 3 : 4);
            v.t = s->declType == "mat2" ? Value::MAT2 : (s->declType == "mat3" ? Value::MAT3 : Value::MAT4);
            v.m.assign((size_t)(n * n), 0.f);
            for (int i = 0; i < n; ++i) v.m[(size_t)(i * n + i)] = 1.f;
        } else if (s->declType == "sampler2D" || s->declType == "samplerCube") {
            v.t = Value::SAMPLER;
            v.sampler = 0;
        } else v = Value::makeFloat(0);
        if (s->init) {
            Value iv = eval(it, s->init.get());
            if (s->declArray > 0 && iv.t == Value::ARRAY) v = iv;
            else if (s->declType == "float") v = Value::makeFloat(toF(iv));
            else if (s->declType == "int") v = Value::makeInt(toI(iv));
            else if (s->declType == "bool") v = Value::makeBool(toB(iv));
            else v = iv;
        }
        it.cur().vars[s->declName] = v;
        return;
    }
    case Stmt::IF: {
        Value c = eval(it, s->cond.get());
        if (toB(c)) exec(it, s->body.get());
        else if (s->elseBody) exec(it, s->elseBody.get());
        return;
    }
    case Stmt::FOR: {
        it.push();
        if (!s->stmts.empty()) exec(it, s->stmts[0].get());
        else if (s->init) eval(it, s->init.get());
        int guard = 0;
        while (true) {
            if (s->cond) {
                Value c = eval(it, s->cond.get());
                if (!toB(c)) break;
            }
            if (++guard > 100000) throw InterpError{"for-løkke: for mange iterationer"};
            try {
                exec(it, s->body.get());
            } catch (InterpError &ie) {
                if (ie.msg == "__break__") break;
                if (ie.msg != "__continue__") throw;
            }
            if (s->incr) eval(it, s->incr.get());
        }
        it.pop();
        return;
    }
    case Stmt::WHILE: {
        int guard = 0;
        while (true) {
            Value c = eval(it, s->cond.get());
            if (!toB(c)) break;
            if (++guard > 100000) throw InterpError{"while: for mange iterationer"};
            try {
                exec(it, s->body.get());
            } catch (InterpError &ie) {
                if (ie.msg == "__break__") break;
                if (ie.msg != "__continue__") throw;
            }
        }
        return;
    }
    case Stmt::RETURN: {
        Value v;
        if (s->init) v = eval(it, s->init.get());
        throw ReturnSignal{v};
    }
    case Stmt::DISCARD:
        throw DiscardSignal{};
    }
}

bool hasQual(const ShaderAST::GlobalDecl &g, const char *q) {
    return g.qual.find(q) != std::string::npos;
}

} // namespace

bool linkProgram(ShaderAST &&vs, ShaderAST &&fs, LinkedProgram &out, std::string &err,
                 const std::unordered_map<std::string, int> &attribBindings) {
    out.vs = std::move(vs);
    out.fs = std::move(fs);
    out.linked = false;
    out.linkError.clear();
    out.attribs.clear();
    out.uniforms.clear();
    out.uniformLoc.clear();
    out.uniformValues.clear();
    out.varyings.clear();
    if (!vs.mainFn || !fs.mainFn) {
        err = "link: mangler main() i en stage";
        return false;
    }
    int nextSlot = 0;
    auto slotUsed = [&](int s) {
        for (auto &a : out.attribs)
            if (a.first == s) return true;
        return false;
    };
    for (auto &g : out.vs.globals) {
        if (!hasQual(g, "attribute")) continue;
        int slot = -1;
        auto b = attribBindings.find(g.name);
        if (b != attribBindings.end()) slot = b->second;
        if (slot < 0) {
            while (slotUsed(nextSlot)) ++nextSlot;
            slot = nextSlot++;
        }
        out.attribs.push_back({slot, g.name});
    }
    int nextLoc = 0;
    auto addUniform = [&](const ShaderAST::GlobalDecl &g) {
        if (out.uniforms.find(g.name) != out.uniforms.end()) return;
        LinkedProgram::UInfo ui;
        ui.location = nextLoc++;
        ui.type = g.type;
        ui.arraySize = g.arraySize > 0 ? g.arraySize : 1;
        out.uniforms[g.name] = ui;
        out.uniformLoc[g.name] = ui.location;
    };
    for (auto &g : out.vs.globals)
        if (hasQual(g, "uniform")) addUniform(g);
    for (auto &g : out.fs.globals)
        if (hasQual(g, "uniform")) addUniform(g);
    out.uniformValues.assign((size_t)std::max(nextLoc, 1), Value::makeFloat(0));
    for (auto &u : out.uniforms) {
        Value v;
        const std::string &t = u.second.type;
        if (t == "float") v = Value::makeFloat(0);
        else if (t == "int") v = Value::makeInt(0);
        else if (t == "sampler2D" || t == "samplerCube") { v.t = Value::SAMPLER; v.sampler = 0; }
        else if (t == "bool") v = Value::makeBool(false);
        else if (t == "vec2" || t == "vec3" || t == "vec4")
            v = splatOrVec(t == "vec2" ? Value::VEC2 : (t == "vec3" ? Value::VEC3 : Value::VEC4), nullptr, 0);
        else if (t == "mat2" || t == "mat3" || t == "mat4") {
            int n = t == "mat2" ? 2 : (t == "mat3" ? 3 : 4);
            v.t = t == "mat2" ? Value::MAT2 : (t == "mat3" ? Value::MAT3 : Value::MAT4);
            v.m.assign((size_t)(n * n), 0.f);
            for (int i = 0; i < n; ++i) v.m[(size_t)(i * n + i)] = 1.f;
        }
        out.uniformValues[(size_t)u.second.location] = v;
    }
    int nextV = 0;
    for (auto &vg : out.vs.globals) {
        if (!hasQual(vg, "varying")) continue;
        bool inFs = false;
        for (auto &fg : out.fs.globals)
            if (hasQual(fg, "varying") && fg.name == vg.name) { inFs = true; break; }
        if (!inFs) continue;
        LinkedProgram::VInfo vi;
        vi.slot = nextV++;
        vi.type = vg.type;
        out.varyings[vg.name] = vi;
    }
    out.linked = true;
    return true;
}

bool runVertexShader(Interp &it, LinkedProgram &prog,
                     const std::vector<Value> &attribsBySlot,
                     Vec4 &outPos, std::vector<Value> &outVaryings) {
    it.prog = &prog;
    it.stageAst = &prog.vs;
    it.scopes.clear();
    it.discarded = false;
    it.error.clear();
    it.push();
    it.uniformsBase = prog.uniformValues.data();
    it.uniformIndex = &prog.uniformLoc;
    for (auto &a : prog.attribs) {
        if (a.first >= 0 && a.first < (int)attribsBySlot.size())
            it.cur().vars[a.second] = attribsBySlot[(size_t)a.first];
    }
    it.cur().vars["gl_Position"] = Value::makeVec(Value::VEC4, 0, 0, 0, 1);
    it.cur().vars["gl_PointSize"] = Value::makeFloat(1);
    auto defVal = [](const std::string &t) {
        if (t == "float") return Value::makeFloat(0);
        if (t == "int") return Value::makeInt(0);
        if (t == "bool") return Value::makeBool(false);
        if (t == "vec2" || t == "vec3" || t == "vec4")
            return splatOrVec(t == "vec2" ? Value::VEC2 : (t == "vec3" ? Value::VEC3 : Value::VEC4), nullptr, 0);
        Value v;
        if (t == "mat2" || t == "mat3" || t == "mat4") {
            int n = t == "mat2" ? 2 : (t == "mat3" ? 3 : 4);
            v.t = t == "mat2" ? Value::MAT2 : (t == "mat3" ? Value::MAT3 : Value::MAT4);
            v.m.assign((size_t)(n * n), 0.f);
        }
        return v;
    };
    for (auto &g : prog.vs.globals)
        if (hasQual(g, "varying")) it.cur().vars[g.name] = defVal(g.type);
    try {
        exec(it, prog.vs.mainFn->body.get());
    } catch (ReturnSignal &) {
    } catch (DiscardSignal &) {
    } catch (InterpError &ie) {
        it.error = ie.msg;
        it.pop();
        return false;
    }
    Value pos = it.cur().vars["gl_Position"];
    for (int i = 0; i < 4; ++i) outPos.v[i] = pos.comp(i);
    outVaryings.assign(prog.varyings.size(), Value::makeFloat(0));
    for (auto &v : prog.varyings) {
        auto f = it.cur().vars.find(v.first);
        if (f != it.cur().vars.end()) outVaryings[(size_t)v.second.slot] = f->second;
    }
    it.pop();
    return true;
}

bool runFragmentShader(Interp &it, LinkedProgram &prog,
                       const std::vector<Value> &varyingsIn,
                       float fragX, float fragY, float fragZ, float invW,
                       bool frontFacing, float pointX, float pointY,
                       Vec4 &outColor, bool &discarded) {
    it.prog = &prog;
    it.stageAst = &prog.fs;
    it.scopes.clear();
    it.discarded = false;
    it.error.clear();
    it.push();
    it.uniformsBase = prog.uniformValues.data();
    it.uniformIndex = &prog.uniformLoc;
    for (auto &v : prog.varyings) {
        if (v.second.slot >= 0 && v.second.slot < (int)varyingsIn.size())
            it.cur().vars[v.first] = varyingsIn[(size_t)v.second.slot];
    }
    it.cur().vars["gl_FragCoord"] = Value::makeVec(Value::VEC4, fragX, fragY, fragZ, invW);
    it.cur().vars["gl_FrontFacing"] = Value::makeBool(frontFacing);
    it.cur().vars["gl_PointCoord"] = Value::makeVec(Value::VEC2, pointX, pointY);
    it.cur().vars["gl_FragColor"] = Value::makeVec(Value::VEC4, 0, 0, 0, 0);
    try {
        exec(it, prog.fs.mainFn->body.get());
    } catch (ReturnSignal &) {
    } catch (DiscardSignal &) {
        it.pop();
        discarded = true;
        return true;
    } catch (InterpError &ie) {
        it.error = ie.msg;
        it.pop();
        return false;
    }
    Value c = it.cur().vars["gl_FragColor"];
    for (int i = 0; i < 4; ++i) outColor.v[i] = c.comp(i);
    discarded = false;
    it.pop();
    return true;
}

} // namespace drif
