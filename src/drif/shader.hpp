#pragma once
// Drif: GLSL ES 1.00-subset — værdier, AST, fortolker og linket program.
#include <array>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "math.hpp"

namespace drif {

struct Value {
    enum T {
        NIL, BOOL, INT, FLOAT, VEC2, VEC3, VEC4,
        MAT2, MAT3, MAT4, SAMPLER, ARRAY
    } t = NIL;
    bool b = false;
    int i = 0;
    float f = 0;
    std::array<float, 4> c = {0, 0, 0, 0};      // vektor-komponenter
    std::vector<float> m;                        // matrix, kolonne-major
    int sampler = 0;
    std::vector<Value> elems;                    // ARRAY
    T elemType = NIL;

    static Value makeFloat(float x) { Value v; v.t = FLOAT; v.f = x; v.c[0] = x; return v; }
    static Value makeInt(int x) { Value v; v.t = INT; v.i = x; v.f = (float)x; v.c[0] = (float)x; return v; }
    static Value makeBool(bool x) { Value v; v.t = BOOL; v.b = x; return v; }
    static Value makeVec(T t, float x, float y, float z = 0, float w = 0) {
        Value v; v.t = t; v.c = {x, y, z, w}; return v;
    }
    int arity() const {
        switch (t) {
        case VEC2: return 2;
        case VEC3: return 3;
        case VEC4: return 4;
        case MAT2: return 4;
        case MAT3: return 9;
        case MAT4: return 16;
        default: return 1;
        }
    }
    float comp(int i) const {
        if (t == ARRAY || t == NIL) return 0;
        if (t == BOOL) return b ? 1.f : 0.f;
        if (t == INT) return (float)i;
        if (t == MAT2 || t == MAT3 || t == MAT4) return m[(size_t)i];
        return c[(size_t)i];
    }
};

inline bool isVecT(Value::T t) { return t == Value::VEC2 || t == Value::VEC3 || t == Value::VEC4; }
inline bool isMatT(Value::T t) { return t == Value::MAT2 || t == Value::MAT3 || t == Value::MAT4; }
inline int matN(Value::T t) { return t == Value::MAT2 ? 2 : (t == Value::MAT3 ? 3 : 4); }
inline Value::T vecTof(int n) { return n == 2 ? Value::VEC2 : (n == 3 ? Value::VEC3 : Value::VEC4); }

// ---------------- AST ----------------
struct Expr {
    enum K {
        NUM, VAR, BIN, UN, CALL, CONSTRUCT, INDEX, SWIZZLE, ASSIGN, TERNARY
    } k;
    Value lit;
    std::string name;
    std::string op;
    std::vector<std::unique_ptr<Expr>> args;
    explicit Expr(K k_) : k(k_) {}
};

struct Stmt {
    enum K { EXPR, DECL, IF, FOR, WHILE, RETURN, BLOCK, DISCARD, EMPTY } k;
    std::string declType, declName;
    int declArray = 0;
    std::unique_ptr<Expr> init;              // decl init / expr / return-værdi / for-init
    std::unique_ptr<Stmt> body, elseBody;   // if/for/while
    std::unique_ptr<Expr> cond, incr;       // for
    std::vector<std::unique_ptr<Stmt>> stmts; // block
    explicit Stmt(K k_) : k(k_) {}
};

struct FuncDef {
    std::string retType;
    std::string name;
    std::vector<std::pair<std::string, std::string>> params; // (type, name)
    std::unique_ptr<Stmt> body;
};

struct ShaderAST {
    ShaderAST() = default;
    ShaderAST(ShaderAST &&) = default;
    ShaderAST &operator=(ShaderAST &&) = default;
    ShaderAST(const ShaderAST &) = delete;
    ShaderAST &operator=(const ShaderAST &) = delete;
    std::vector<FuncDef> funcs;
    FuncDef *mainFn = nullptr;
    struct GlobalDecl { std::string qual, type, name; int arraySize = 0; };
    std::vector<GlobalDecl> globals;
};

// ---------------- linket program ----------------
struct LinkedProgram {
    ShaderAST vs, fs;
    bool linked = false;
    std::string linkError;
    // attributter: slot -> navn
    std::vector<std::pair<int, std::string>> attribs;
    // uniforms: navn -> (lokation, type, arraySize)
    struct UInfo { int location = -1; std::string type; int arraySize = 1; };
    std::unordered_map<std::string, UInfo> uniforms;
    std::unordered_map<std::string, int> uniformLoc; // navn -> location (hurtig opslag)
    std::vector<Value> uniformValues; // pr. location
    // varyings: navn -> (slot, type)
    struct VInfo { int slot = -1; std::string type; };
    std::unordered_map<std::string, VInfo> varyings;
};

// ---------------- fortolker ----------------
struct Scope {
    std::unordered_map<std::string, Value> vars;
};

struct Interp {
    LinkedProgram *prog = nullptr;
    ShaderAST *stageAst = nullptr;             // aktiv stage (vs eller fs)
    std::vector<Scope> scopes;
    Value *uniformsBase = nullptr;             // prog->uniformValues.data()
    std::unordered_map<std::string, int> *uniformIndex = nullptr;
    std::vector<Value> *attribs = nullptr;     // vertex: attributter pr. slot
    std::vector<Value> *varyingsIn = nullptr;  // fragment: interpolerede varyings
    std::unordered_map<std::string, int> *varyingIndex = nullptr;
    Value fragColor;
    bool discarded = false;
    int callDepth = 0;
    std::string error;
    // tekstur-callback sat af GL-laget: (ctx, enhed, u, v, lodBias) -> vec4
    Vec4 (*sampleTex)(void *ctx, int unit, float u, float v, float lod) = nullptr;
    void *sampleCtx = nullptr;

    Scope &cur() { return scopes.back(); }
    void push() { scopes.emplace_back(); }
    void pop() { scopes.pop_back(); }
    Value *find(const std::string &n) {
        for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
            auto f = it->vars.find(n);
            if (f != it->vars.end()) return &f->second;
        }
        if (uniformIndex) {
            auto u = uniformIndex->find(n);
            if (u != uniformIndex->end()) return &uniformsBase[u->second];
        }
        return nullptr;
    }
};

// Kompilér GLSL-kilde. Returnerer false ved fejl (err udfyldes).
bool compileShader(const std::string &src, bool isVertex, ShaderAST &out, std::string &err);

// Link et program ud fra kompilerede vertex/fragment-AST'er.
// attribBindings: navn -> ønsket slot (glBindAttribLocation før link).
bool linkProgram(ShaderAST &&vs, ShaderAST &&fs, LinkedProgram &out, std::string &err,
                 const std::unordered_map<std::string, int> &attribBindings);

// Kør vertex-shader for ét punkt.
bool runVertexShader(Interp &it, LinkedProgram &prog,
                     const std::vector<Value> &attribsBySlot,
                     Vec4 &outPos, std::vector<Value> &outVaryings);

// Kør fragment-shader for ét fragment.
bool runFragmentShader(Interp &it, LinkedProgram &prog,
                       const std::vector<Value> &varyingsIn,
                       float fragX, float fragY, float fragZ, float invW,
                       bool frontFacing, float pointX, float pointY,
                       Vec4 &outColor, bool &discarded);

} // namespace drif
