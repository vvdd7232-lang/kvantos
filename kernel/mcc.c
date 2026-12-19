/* Mini C compiler for the in-system workshop. Emits native i386/x86-64 machine code,
   not interpreted bytecode. No heap, FPU, host compiler, assembler or linker.
   Deliberately a documented subset, not an ISO C implementation. */
#include "mcc.h"
#include "kvapp.h"
#include "../build/mcc_user_blob.h"
#ifdef MCC_HOSTTEST
#include <string.h>
#endif

#define CODE_MAX 24000
#define DATA_MAX 8000
_Static_assert(CODE_MAX<=0x6000 && DATA_MAX<=0x2000 && 0x6000+sizeof(mcc_user_text)<=0x8000,"isolated adapter layout");
#define SYM_MAX 256
#define LOCAL_MAX 128
#define FIX_MAX 1024
#define ARG_MAX 8
#define NAME_MAX 48

enum { ID = 256, NUM, STR, INT, CHAR, VOID, CONST, IF, ELSE, WHILE, FOR,
       RETURN, BREAK, CONTINUE, EQ, NE, LE, GE, SHL, SHR, AND, OR,
       INC, DEC, ADDSET, SUBSET, MULSET, DIVSET, MODSET, SIZEOF, STRUCT, TYPEDEF, ARROW,
       DO, SWITCH, CASE, DEFAULT, ENUM };
enum { TY_INT, TY_CHAR, TY_VOID }; /* adding 4 adds one pointer indirection */
enum { GLOBAL, FUNCTION, BUILTIN };
typedef struct {
    char name[NAME_MAX];
    int kind, type, argc, args[ARG_MAX], defined, address, count;
} symbol_t;
typedef struct { char name[NAME_MAX]; int type, offset, count; } local_t;
typedef struct { int where, in_data, target, function, relative; } fix_t;
typedef struct { int type, lvalue, array_bytes; } expr_t;
typedef struct { int again, first_break; } loop_t;

/* Compiler workspace is BSS: the kernel task stack is only 8 KiB. */
static u8 code[CODE_MAX], data[DATA_MAX];
static symbol_t symbols[SYM_MAX];
static local_t locals[LOCAL_MAX];
static fix_t fixes[FIX_MAX];
static loop_t loops[8];
static int breaks[256];
static struct { int nb_start, def_at; } switches[8];
static int continues[64];                 /* do-loop continues, patched later */
static int ncont;
static struct { int at, value; } cases[64];
static int nswitch, ncase;
/* enum constants become numbers at parse time */
static struct { char name[NAME_MAX]; int value; } consts[64];
static int nconst;
static int find_const(const char *n) {
    for (int i=0;i<nconst;i++) if (!strcmp(consts[i].name,n)) return i;
    return -1;
}
static int nc, nd, ns, nl, nf, nb, nloop, local_bytes, depth, return_type,target_isolated;
static const char *input;
static int token, line, token_line, tokens, error_line;
static u32 value;
static char word[NAME_MAX], literal[512];
static int literal_len;
static const char *error_text;

static void fail(const char *message) {
    if (!error_text) { error_text = message; error_line = token_line; }
}
static int enter(void) {
    if (error_text) return 0;
    if (++depth > 24) { fail("nesting limit (24)"); depth--; return 0; }
    return !error_text;
}
static int letter(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int digit(int c) { return c >= '0' && c <= '9'; }
#include "mcc_pp.h"

static int escape(void) {
    int c = (u8)*input++;
    if (c == 'n') return '\n';
    if (c == 'r') return '\r';
    if (c == 't') return '\t';
    if (c == '0') return 0;
    if (c == '\\' || c == '\'' || c == '"') return c;
    fail("unsupported escape");
    return c;
}
static void next(void) {
    if (error_text) { token = 0; return; }
    if (++tokens > 24000) { fail("too many tokens"); token = 0; return; }
    for (;;) {
        while (*input == ' ' || *input == '\t' || *input == '\r' || *input == '\n')
            if (*input++ == '\n') line++;
        if (input[0] == '/' && input[1] == '/') {
            while (*input && *input != '\n') input++;
        } else if (input[0] == '/' && input[1] == '*') {
            input += 2;
            while (*input && !(input[0] == '*' && input[1] == '/'))
                if (*input++ == '\n') line++;
            if (!*input) { fail("unterminated comment"); token = 0; return; }
            input += 2;
        } else break;
    }
    token_line = line;
    token = (u8)*input;
    if (!token) return;
    if (letter(token)) {
        int n = 0;
        while (letter((u8)*input) || digit((u8)*input)) {
            if (n < NAME_MAX - 1) word[n++] = *input;
            else fail("identifier too long");
            input++;
        }
        word[n] = 0;
        static const struct { const char *name; int id; } keywords[] = {
            {"int",INT}, {"char",CHAR}, {"void",VOID}, {"const",CONST},
            {"if",IF}, {"else",ELSE}, {"while",WHILE}, {"for",FOR},
            {"return",RETURN}, {"break",BREAK}, {"continue",CONTINUE}, {"sizeof",SIZEOF}, {"struct",STRUCT}, {"typedef",TYPEDEF},
            {"do",DO}, {"switch",SWITCH}, {"case",CASE}, {"default",DEFAULT}, {"enum",ENUM}
        };
        token = ID;
        for (unsigned i = 0; i < sizeof(keywords)/sizeof(keywords[0]); i++)
            if (!strcmp(word, keywords[i].name)) { token = keywords[i].id; break; }
        return;
    }
    if (digit(token)) {
        u32 base = 10;
        value = 0;
        if (input[0] == '0' && (input[1] == 'x' || input[1] == 'X')) { base = 16; input += 2; }
        else if (input[0] == '0' && digit(input[1])) base = 8;
        int n = 0;
        while (digit(*input) || (base == 16 && ((*input >= 'a' && *input <= 'f') || (*input >= 'A' && *input <= 'F')))) {
            u32 d = digit(*input) ? (u32)(*input - '0') : (u32)((*input | 32) - 'a' + 10);
            if (d >= base || value > (0xFFFFFFFFu - d) / base) fail("integer literal out of range");
            value = value * base + d; input++; n++;
        }
        if (!n) fail("expected digits");
        if (*input == 'u' || *input == 'U') input++; /* arithmetic remains signed int */
        token = NUM;
        return;
    }
    if (token == '"' || token == '\'') {
        int quote = *input++;
        literal_len = 0;
        while (*input && *input != quote && *input != '\n') {
            int c = (u8)*input++;
            if (c == '\\') { if (!*input) break; c = escape(); }
            if (literal_len < (int)sizeof(literal) - 1) literal[literal_len++] = (char)c;
            else fail("literal too long (511 bytes)");
        }
        if (*input != quote) fail("unterminated literal");
        else input++;
        literal[literal_len] = 0;
        token = STR;
        if (quote == '\'') {
            if (literal_len != 1) fail("expected one character");
            value = (u8)literal[0]; token = NUM;
        }
        return;
    }
    static const struct { const char *s; int id; } pairs[] = {
        {"->",ARROW},{"==",EQ},{"!=",NE},{"<=",LE},{">=",GE},{"<<",SHL},{">>",SHR},
        {"&&",AND},{"||",OR},{"++",INC},{"--",DEC},{"+=",ADDSET},{"-=",SUBSET},
        {"*=",MULSET},{"/=",DIVSET},{"%=",MODSET}
    };
    for (unsigned i = 0; i < sizeof(pairs)/sizeof(pairs[0]); i++)
        if (input[0] == pairs[i].s[0] && input[1] == pairs[i].s[1]) {
            token = pairs[i].id; input += 2; return;
        }
    input++;
    if (token == '#') fail("preprocessor not supported; built-in API needs no include");
}
static int accept(int t) { if (token != t) return 0; next(); return 1; }
static void expect(int t) { if (!accept(t)) fail("unexpected token"); }
#include "mcc_types.h"

static int is_type(void) { return token == INT || token == CHAR || token == VOID || token == CONST || token == STRUCT || (token==ID && alias_find(word)>=0); }
static int parse_type(void) {
    accept(CONST);
    int t = TY_INT;
    if(token==STRUCT)return record_type();
    if(token==ID && alias_find(word)>=0) {t=aliases[alias_find(word)].type;next();return t;}
    if (token == INT) t = TY_INT;
    else if (token == CHAR) t = TY_CHAR;
    else if (token == VOID) t = TY_VOID;
    else { fail("expected int, char or void"); return t; }
    next();
    return t;
}
static int pointer_type(int t) {
    while (accept('*')) { if((t&28)>=16)fail("pointer depth limit");else t+=4; accept(CONST); }
    return t;
}
static void name_copy(char *dst) {
    if (token != ID) { fail("expected name"); dst[0] = 0; return; }
    /* word always fits NAME_MAX; unlike libc strncpy the kernel terminates. */
    strcpy(dst, word); next();
}
static void byte(int b) { if (nc >= CODE_MAX) fail("code limit (24000 bytes)"); else code[nc++] = (u8)b; }
static void put32(u8 *dst, int at, u32 v) {
    if (error_text) return;
    for (int i = 0; i < 4; i++) dst[at + i] = (u8)(v >> (8 * i));
}
static void imm(u32 n) { for (int i = 0; i < 4; i++) byte(n >> (8 * i)); }
static int reserve_data(int bytes) {
    int at = nd;
    if (bytes < 0 || bytes > DATA_MAX - nd) fail("data limit (8000 bytes)");
    else { memset(data + nd, 0, (size_t)bytes); nd += bytes; }
    return at;
}
static int string_data(const char *s, int bytes) {
    int at = reserve_data(bytes);
    if (!error_text) memcpy(data + at, s, (size_t)bytes);
    return at;
}
static void fix(int where, int in_data, int target, int function, int relative) {
    if (nf >= FIX_MAX) fail("too many relocations");
    else fixes[nf++] = (fix_t){where, in_data, target, function, relative};
}
static void wide(int enabled) { if (MCC_TARGET64 && enabled) byte(0x48); }
/* Pointer offsets are signed C ints, widened before address arithmetic. */
static int stride(int type) {
    int bytes=type_bytes(type-4);
    if(type==TY_VOID+4)return 4; /* preserve the old void-pointer arithmetic extension */
    if(!bytes)fail("pointer arithmetic needs a complete element type");
    return bytes;
}
static void scale(int type, int reg) {
    int step = stride(type);
    if (MCC_TARGET64) { byte(0x48); byte(0x63); byte(reg ? 0xC9 : 0xC0); }
    if (step==4 || step==8) {wide(1);byte(0xC1);byte(reg?0xE1:0xE0);byte(step==8?3:2);}
    else if(step>1) {wide(1);byte(0x69);byte(reg?0xC9:0xC0);imm((u32)step);}
}
static void address(int data_offset) { byte(0xB8); fix(nc,0,data_offset,0,0); imm(0); }
static int jump(int condition) {
    if (condition) { byte(0x0F); byte(condition); } else byte(0xE9);
    int at = nc; imm(0); return at;
}
static void patch(int at, int target) { if (!error_text) put32(code, at, (u32)(target - at - 4)); }
static void jump_to(int target) { int at = jump(0); patch(at, target); }
static void test(void) { wide(1); byte(0x85); byte(0xC0); }
static int find(const char *name) {
    for (int i = 0; i < ns; i++) if (!strcmp(name, symbols[i].name)) return i;
    return -1;
}
static int symbol(const char *name, int kind, int type) {
    if(alias_find(name)>=0)fail("name conflicts with typedef");
    if (ns >= SYM_MAX) { fail("too many symbols"); return 0; }
    symbol_t *s = &symbols[ns];
    memset(s,0,sizeof(*s)); strcpy(s->name,name); s->kind=kind; s->type=type; s->address=-1;
    return ns++;
}
static void local(const char *name, int type, int offset) {
    if(alias_find(name)>=0)fail("local conflicts with typedef");
    if (nl >= LOCAL_MAX) { fail("too many locals"); return; }
    if (!type_bytes(type)) fail("variable has void or incomplete type");
    for (int i = nl - 1; i >= 0; i--) if (!strcmp(name,locals[i].name)) {
        /* Block shadowing is deliberately not supported. */
        fail("duplicate local name"); break;
    }
    strcpy(locals[nl].name,name); locals[nl].type=type; locals[nl].offset=offset; locals[nl++].count=0;
}
static void rvalue(expr_t *e) {
    e->array_bytes=0; /* arrays already leave their decayed address in the accumulator */
    if(is_record(e->type)) {fail("aggregate values are unsupported; use fields or pointers");return;}
    if (e->lvalue) {
        if (e->type == TY_CHAR) { byte(0x0F); byte(0xBE); byte(0x00); }
        else { wide(is_pointer(e->type)); byte(0x8B); byte(0x00); }
        e->lvalue = 0;
    }
}
static void store(int type) { /* address in ecx, value in eax */
    if(is_record(type)) {fail("aggregate assignment is unsupported");return;}
    wide(is_pointer(type)); byte(type == TY_CHAR ? 0x88 : 0x89); byte(0x01);
    if (type == TY_CHAR) { byte(0x0F); byte(0xBE); byte(0xC0); }
}
/* Literal extents only: bounded before multiplication, no VLA/incomplete arrays. */
static int array_count(int t, int limit) {
    if(!accept('[')) return 0;
    int bytes=type_bytes(t), count=0;
    if(!bytes || (t&28)>=16 || token!=NUM || !value || value>(u32)(limit/bytes))
        fail("array needs a positive literal size within storage limit");
    else count=(int)value;
    next();expect(']');
    if(token=='[') fail("multidimensional arrays are not supported");
    return count;
}
static expr_t expression(int minimum);
static expr_t unary(void);

static expr_t change(expr_t e, int op, int post) {
    if (!e.lvalue) fail("increment needs a variable");
    byte(0x50); rvalue(&e);
    wide(is_pointer(e.type)); byte(0x89); byte(0xC2); /* old value */
    int step=is_pointer(e.type)?stride(e.type):1;
    wide(is_pointer(e.type));byte(step>127?0x81:0x83);byte(op==INC?0xC0:0xE8);
    if(step>127)imm((u32)step);else byte(step);
    byte(0x59); store(e.type);
    if (post) { wide(is_pointer(e.type)); byte(0x89); byte(0xD0); }
    return e;
}
static expr_t postfix(expr_t e) {
    while (!error_text) {
        if (accept('[')) {
            rvalue(&e);
            if (!is_pointer(e.type)) { fail("index needs a pointer"); break; }
            byte(0x50);
            expr_t index = expression(1); rvalue(&index); expect(']');
            scale(e.type,0);
            byte(0x59); wide(1); byte(0x01); byte(0xC8);
            e.type -= 4; e.lvalue = 1;
        } else if(token=='.' || token==ARROW) {
            int arrow=token==ARROW;next();
            if(arrow) {
                rvalue(&e);
                if(!is_pointer(e.type)) {fail("arrow needs a struct pointer");break;}
                e.type-=4;
            }
            if(!is_record(e.type) || (!e.lvalue && !arrow)) {fail("member access needs a struct object");break;}
            int id=e.type>>5, field=-1;
            if(id>=nrecords || !records[id].complete) {fail("member access on incomplete struct");break;}
            char name[NAME_MAX];name_copy(name);
            for(int i=0;i<records[id].count;i++)if(!strcmp(name,members[records[id].first+i].name))field=records[id].first+i;
            if(field<0) {fail("unknown struct member");break;}
            if(members[field].offset) {wide(1);byte(0x05);imm((u32)members[field].offset);}
            e.type=members[field].type;e.array_bytes=members[field].count*type_bytes(e.type);
            e.lvalue=!e.array_bytes;if(e.array_bytes)e.type+=4;
        } else if (token == INC || token == DEC) { int op=token; next(); e=change(e,op,1); }
        else break;
    }
    return e;
}
static expr_t primary(void) {
    expr_t e = {TY_INT,0,0};
    if (token == NUM) { byte(0xB8); imm(value); next(); }
    else if (token == STR) {
        e.type = TY_CHAR + 4; e.array_bytes=literal_len+1;
        address(string_data(literal, literal_len + 1)); next();
    } else if (accept('(')) { e = expression(1); expect(')'); }
    else if (token == ID) {
        char name[NAME_MAX]; name_copy(name);
        int c=find_const(name);
        if (c>=0 && !accept('(')) { byte(0xB8); imm((u32)consts[c].value); }
        else if (accept('(')) {
            int s = find(name), argc = 0;
            if (s < 0 || symbols[s].kind == GLOBAL) { fail("unknown function"); return e; }
            if (token != ')') do {
                expr_t arg = expression(1); rvalue(&arg); byte(0x50);
                if (++argc > ARG_MAX) { fail("at most 8 arguments"); break; }
            } while (accept(','));
            expect(')');
            if (symbols[s].argc >= 0 ? argc != symbols[s].argc : argc < -symbols[s].argc)
                fail("wrong argument count");
            /* Evaluation is left-to-right; reverse the pushed words for our stack calling convention. */
            for (int i = 0; i < argc / 2; i++) {
                wide(1); byte(0x8B); byte(0x44); byte(0x24); byte(i*MCC_WORD);
                wide(1); byte(0x8B); byte(0x54); byte(0x24); byte((argc-1-i)*MCC_WORD);
                wide(1); byte(0x89); byte(0x54); byte(0x24); byte(i*MCC_WORD);
                wide(1); byte(0x89); byte(0x44); byte(0x24); byte((argc-1-i)*MCC_WORD);
            }
            if (symbols[s].kind == BUILTIN) {
                const char *name=symbols[s].name;
                if(target_isolated && (!strcmp(name,"beep") ||
                   !strcmp(name,"log")))fail("API unavailable in isolated target (beep/log)");
                if (MCC_TARGET64) {
                    /* Private stack ABI -> SysV, preserving the original stack
                       even inside nested expressions and odd-sized frames. */
                    static const int regs[] = {0x7C,0x74,0x54,0x4C,0x44,0x4C};
                    for (int i=0; i<argc && i<6; i++) {
                        byte(i<4 ? 0x48 : 0x4C); byte(0x8B);
                        byte(regs[i]); byte(0x24); byte(i*8);
                    }
                    byte(0x49); byte(0x89); byte(0xE3); /* r11 = argument stack */
                    byte(0x53); wide(1); byte(0x89); byte(0xE3); /* save rbx, rbx=rsp */
                    wide(1); byte(0x83); byte(0xE4); byte(0xF0); /* align rsp */
                    if (argc>6) {
                        wide(1); byte(0x83); byte(0xEC); byte(16);
                        for(int i=6;i<argc;i++) {
                            byte(0x49); byte(0x8B); byte(0x43); byte(i*8);
                            wide(1); byte(0x89); byte(0x44); byte(0x24); byte((i-6)*8);
                        }
                    }
                    address(0); wide(1); byte(0x8B); byte(0x00);
                    byte(0x4C); byte(0x8B); byte(0x90); imm((u32)symbols[s].address);
                    byte(0x31); byte(0xC0); /* SysV variadic: no vector arguments */
                    byte(0x41); byte(0xFF); byte(0xD2); /* call r10 */
                    wide(1); byte(0x89); byte(0xDC); byte(0x5B); /* rsp=rbx; pop rbx */
                } else {
                    byte(0xA1); fix(nc,0,0,0,0); imm(0);
                    byte(0xFF); byte(0x90); imm((u32)symbols[s].address);
                }
            } else { byte(0xE8); fix(nc,0,s,1,1); imm(0); }
            if (argc) { wide(1); byte(0x81); byte(0xC4); imm((u32)argc*MCC_WORD); }
            e.type = symbols[s].type;
        } else {
            int l;
            for (l = nl-1; l >= 0; l--) if (!strcmp(name,locals[l].name)) break;
            if (l >= 0) {
                wide(1); byte(0x8D); byte(0x85); imm((u32)locals[l].offset); e.type=locals[l].type;
                e.array_bytes=locals[l].count*type_bytes(e.type);
            } else {
                int s = find(name);
                if (s < 0 || symbols[s].kind != GLOBAL) { fail("unknown variable"); return e; }
                address(symbols[s].address); e.type=symbols[s].type;
                e.array_bytes=symbols[s].count*type_bytes(e.type);
            }
            e.lvalue = !e.array_bytes;
            if(e.array_bytes) e.type+=4;
        }
    } else { fail("expected expression"); return e; }
    e=postfix(e);
    return e;
}
static expr_t unary(void) {
    expr_t e = {TY_INT,0,0};
    if (!enter()) return e;
    int op = token;
    if (accept(SIZEOF)) {
        /* Parse/check normally, but discard ALL emission: never evaluate operands,
           retain string storage, or leave relocations pointing into dead code. */
        int saved_code=nc, saved_data=nd, saved_fixes=nf, bytes;
        int paren=accept('(');
        if(paren && is_type()) {
            int t=parse_type(); t=pointer_type(t); bytes=type_bytes(t);
        } else {
            e=paren?expression(1):unary();
            bytes=e.array_bytes?e.array_bytes:type_bytes(e.type);
        }
        if(paren) expect(')');
        if(!bytes) fail("sizeof void is not supported");
        nc=saved_code;nd=saved_data;nf=saved_fixes;
        e=(expr_t){TY_INT,0,0};byte(0xB8);imm((u32)bytes);
    } else if (op == '+' || op == '-' || op == '!' || op == '~' || op == '*' || op == '&' || op == INC || op == DEC) {
        next(); e = unary();
        if (op == '&') {
            if (!e.lvalue) fail(e.array_bytes?"address-of whole array is not supported":"address-of needs a variable");
            if((e.type&28)>=16)fail("pointer depth limit");else e.type+=4;
            e.lvalue=0;
        } else if (op == INC || op == DEC) e=change(e,op,0);
        else {
            rvalue(&e);
            if (op == '*') { if (!is_pointer(e.type)) fail("dereference needs a pointer"); e.type-=4; e.lvalue=1; }
            if (op == '-') { byte(0xF7); byte(0xD8); }
            if (op == '~') { byte(0xF7); byte(0xD0); }
            if (op == '!') { test(); byte(0x0F); byte(0x94); byte(0xC0); byte(0x0F); byte(0xB6); byte(0xC0); e.type=TY_INT; }
        }
    } else if (accept('(')) {
        if (is_type()) {
            int t=parse_type(); t=pointer_type(t);
            expect(')');
            e=unary();
            rvalue(&e);
            if (t==TY_CHAR) { byte(0x0F); byte(0xBE); byte(0xC0); }
            /* int/pointer/void widen in place: only char narrows */
            e.type=t; e.lvalue=0; e.array_bytes=0;
        } else { e=expression(1); expect(')'); e=postfix(e); }
    } else e=primary();
    depth--; return e;
}
static int precedence(int t) {
    switch(t) {
        case '=': case ADDSET: case SUBSET: case MULSET: case DIVSET: case MODSET: return 1;
        case OR:return 2; case AND:return 3; case '|':return 4; case '^':return 5; case '&':return 6;
        case EQ:case NE:return 7; case '<':case '>':case LE:case GE:return 8;
        case SHL:case SHR:return 9; case '+':case '-':return 10; case '*':case '/':case '%':return 11;
        default:return 0;
    }
}
static void binary(int op, int pointers) { /* lhs ecx, rhs eax */
    switch (op) {
        case '+':wide(pointers);byte(0x01);byte(0xC8);break;
        case '-':wide(pointers);byte(0x29);byte(0xC1);wide(pointers);byte(0x89);byte(0xC8);break;
        case '*':byte(0x0F);byte(0xAF);byte(0xC1);break;
        case '/':case '%':
            byte(0x89);byte(0xC2);byte(0x89);byte(0xC8);byte(0x89);byte(0xD1);
            byte(0x99);byte(0xF7);byte(0xF9);
            if(op=='%'){byte(0x89);byte(0xD0);} break;
        case '&':byte(0x21);byte(0xC8);break; case '|':byte(0x09);byte(0xC8);break;
        case '^':byte(0x31);byte(0xC8);break;
        case SHL:case SHR:
            byte(0x89);byte(0xC2);byte(0x89);byte(0xC8);byte(0x89);byte(0xD1);
            byte(0xD3);byte(op==SHL?0xE0:0xF8);break;
        default: {
            wide(pointers);byte(0x39);byte(0xC1);
            int cc=op==EQ?0x94:op==NE?0x95:op=='<'?0x9C:op=='>'?0x9F:op==LE?0x9E:0x9D;
            byte(0x0F);byte(cc);byte(0xC0);byte(0x0F);byte(0xB6);byte(0xC0);break;
        }
    }
}
static expr_t expression(int minimum) {
    expr_t left = {TY_INT,0,0};
    if (!enter()) return left;
    left=unary();
    while (!error_text && precedence(token) >= minimum) {
        int op=token, prec=precedence(op); next();
        if (prec==1) {
            if (!left.lvalue) { fail("assignment needs a variable"); break; }
            byte(0x50);
            if (op!='=') { rvalue(&left); byte(0x50); }
            expr_t right=expression(1); rvalue(&right);
            if (op!='=') {
                byte(0x59);
                int base=op==ADDSET?'+':op==SUBSET?'-':op==MULSET?'*':op==DIVSET?'/':'%';
                if (is_pointer(left.type) && (base=='+' || base=='-')) scale(left.type,0);
                binary(base,is_pointer(left.type));
            }
            byte(0x59); store(left.type); left.lvalue=0;
        } else if (op==AND || op==OR) {
            rvalue(&left); test(); int short_jump=jump(op==AND?0x84:0x85);
            expr_t right=expression(prec+1); rvalue(&right);
            test(); byte(0x0F);byte(0x95);byte(0xC0);byte(0x0F);byte(0xB6);byte(0xC0);
            int end=jump(0); patch(short_jump,nc); byte(0xB8);imm(op==OR);patch(end,nc);
            left=(expr_t){TY_INT,0,0};
        } else {
            rvalue(&left); byte(0x50);
            expr_t right=expression(prec+1); rvalue(&right); byte(0x59);
            int lp=is_pointer(left.type), rp=is_pointer(right.type);
            if ((op=='+' || op=='-') && lp && !rp) scale(left.type,0);
            if (op=='+' && !lp && rp) scale(right.type,1);
            binary(op,lp||rp);
            if (op=='-' && lp && rp) {
                int step=stride(left.type);
                if(step>1) {byte(0xB9);imm((u32)step);wide(1);byte(0x99);wide(1);byte(0xF7);byte(0xF9);}
                left.type=TY_INT;
            } else if(op=='+' && !lp && rp) left.type=right.type;
            else if(prec<10 || (!lp && !rp)) left.type=TY_INT;
            left.lvalue=0;
        }
    }
    if (!error_text && minimum<=1 && token=='?') {
        next();
        rvalue(&left); test();
        int no=jump(0x84);
        expr_t yes=expression(1); rvalue(&yes);
        expect(':');
        int end=jump(0);
        patch(no,nc);
        expr_t alt=expression(1); rvalue(&alt);
        patch(end,nc);
        if (is_pointer(yes.type) && yes.type==alt.type) left=yes;
        else left=(expr_t){TY_INT,0,0};
        left.lvalue=0;
    }
    depth--; return left;
}
static void discard_expression(void) { expr_t e=expression(1);rvalue(&e); }
static void declarations(void) {
    int base=parse_type();
    do {
        int t=pointer_type(base); char name[NAME_MAX];name_copy(name);
        int count=array_count(t,LOCAL_MAX*MCC_WORD);
        int size=type_bytes(t);
        int bytes=count?count*size:is_record(t)?size:MCC_WORD;
        local_bytes+=(bytes+MCC_WORD-1)&~(MCC_WORD-1);
        if(local_bytes>LOCAL_MAX*MCC_WORD)fail("local stack limit");
        local(name,t,-local_bytes);
        if(!error_text) locals[nl-1].count=count;
        if (accept('=')) {
            if(count || is_record(t)) {fail("aggregate initializers are not supported");return;}
            expr_t e=expression(1);rvalue(&e);
            wide(1);byte(0x8D);byte(0x8D);imm((u32)-local_bytes); store(t);
        }
    } while (!error_text && accept(','));
    expect(';');
}
static void statement(void);
static void loop_body(int again, int exit) {
    if (nloop>=8) {fail("loop nesting limit (8)");return;}
    loops[nloop++]=(loop_t){again,nb};
    statement(); jump_to(again); patch(exit,nc);
    int start=loops[--nloop].first_break;
    while(nb>start) patch(breaks[--nb],nc);
}
static void statement(void) {
    if(!enter()) return;
    if(accept('{')) {
        int scope=nl;
        while(!error_text && token && token!='}') {
            if(is_type()) declarations(); else statement();
        }
        expect('}');nl=scope;
    } else if(accept(IF)) {
        expect('(');discard_expression();expect(')');test();int no=jump(0x84);
        statement();
        if(accept(ELSE)){int end=jump(0);patch(no,nc);statement();patch(end,nc);}else patch(no,nc);
    } else if(accept(WHILE)) {
        int again=nc;expect('(');discard_expression();expect(')');test();int exit=jump(0x84);
        loop_body(again,exit);
    } else if(accept(FOR)) {
        int scope=nl;expect('(');
        if(is_type())declarations();else {if(token!=';')discard_expression();expect(';');}
        int cond=nc;
        if(token!=';')discard_expression();else {byte(0xB8);imm(1);}
        expect(';');test();int exit=jump(0x84), body=jump(0), again=nc;
        if(token!=')')discard_expression();
        expect(')');jump_to(cond);patch(body,nc);
        loop_body(again,exit);nl=scope;
    } else if(accept(DO)) {
        if (nloop>=8) {fail("loop nesting limit (8)");return;}
        int body=nc, cont_start=ncont;
        loops[nloop++]=(loop_t){-1,nb};     /* again = condition, set below */
        statement();
        expect(WHILE); expect('(');
        loops[nloop-1].again=nc;            /* continue jumps to the test */
        while(ncont>cont_start) patch(continues[--ncont],nc);
        discard_expression();
        expect(')');
        expect(';');
        test(); int exit=jump(0x84);
        jump_to(body);
        patch(exit,nc);
        int start=loops[--nloop].first_break;
        while(nb>start) patch(breaks[--nb],nc);
    } else if(accept(SWITCH)) {
        if (nswitch>=8) {fail("switch nesting limit (8)");return;}
        expect('('); expr_t sel=expression(1); rvalue(&sel); expect(')');
        byte(0x50);                         /* push the selector            */
        int skip=jump(0);                   /* -> dispatch, built below     */
        int case_start=ncase, nb_start=nb;
        switches[nswitch].nb_start=nb_start;
        switches[nswitch].def_at=-1;
        nswitch++;
        statement();                        /* the { ... } body, case labels inside */
        int tail=jump(0);                   /* falling off the body -> end */
        patch(skip,nc);                     /* dispatch starts here        */
        for (int i=case_start; i<ncase && !error_text; i++) {
            /* cmp dword [esp/rsp], imm32 ; je case */
            byte(0x81); byte(0x7C); byte(0x24); byte(0x00); imm((u32)cases[i].value);
            int j=jump(0x84); patch(j,cases[i].at);
        }
        int dflt=switches[nswitch-1].def_at;
        if (dflt>=0) { int j=jump(0); patch(j,dflt); }   /* default      */
        patch(tail,nc);                     /* end of the switch           */
        int end=nc;
        wide(1); byte(0x81); byte(0xC4); imm((u32)MCC_WORD);   /* drop selector */
        nswitch--;
        while(nb>switches[nswitch].nb_start) patch(breaks[--nb],end);
        ncase=case_start;
    } else if(accept(RETURN)) {
        if(token!=';') {
            expr_t result=expression(1);rvalue(&result);
            if((return_type==TY_VOID)!=(result.type==TY_VOID))fail("return type mismatch");
        } else {
            if(return_type!=TY_VOID)fail("return needs a value");
            byte(0x31);byte(0xC0);
        }
        if(return_type==TY_CHAR){byte(0x0F);byte(0xBE);byte(0xC0);}
        expect(';');byte(0xC9);byte(0xC3);
    } else if(token==CASE || token==DEFAULT) {
        int is_default=token==DEFAULT;
        next();
        if (is_default) {
            if (!nswitch) fail("default outside switch");
            else if (switches[nswitch-1].def_at>=0) fail("duplicate default");
            else switches[nswitch-1].def_at=nc;
        } else {
            int v=0;
            if (token==NUM) { v=(int)value; next(); }
            else if (accept('-')) { if(token!=NUM)fail("case needs a constant");else{v=-(int)value;next();} }
            else fail("case needs a constant");
            if (!nswitch) fail("case outside switch");
            else if (ncase>=64) fail("too many cases");
            else { cases[ncase].at=nc; cases[ncase].value=v; ncase++; }
        }
        if (!accept(':')) fail("expected ':' after case");
        depth--; return;
    } else if(token==BREAK || token==CONTINUE) {
        int op=token;next();expect(';');
        if(op==CONTINUE) {
            if(!nloop)fail("continue outside loop");
            else if(loops[nloop-1].again<0) {
                /* do-loop: the condition address is not known yet */
                if(ncont>=64)fail("too many continues");
                else continues[ncont++]=jump(0);
            }
            else jump_to(loops[nloop-1].again);
        } else {
            if(!nloop && !nswitch)fail("break outside loop");
            else if(nb>=256)fail("too many breaks");
            else breaks[nb++]=jump(0);
        }
    } else if(!accept(';')) {discard_expression();expect(';');}
    depth--;
}

/* Normalize API slots to the selected target, also for host tests. */
#define SLOT(field) (MCC_WORD + ((offsetof(kv_api_t,field)-offsetof(kv_api_t,width))/sizeof(void *))*MCC_WORD)
static void builtins(void) {
    static const struct {const char *name;int argc,type,offset;} list[]={
#define API(name,count,type) {#name,count,type,SLOT(name)}
        API(width,0,TY_INT),API(height,0,TY_INT),API(rgb,3,TY_INT),
        API(clear,1,TY_VOID),API(pixel,3,TY_VOID),API(fill,5,TY_VOID),API(rect,5,TY_VOID),
        API(line,5,TY_VOID),API(text,5,TY_VOID),API(text_width,1,TY_INT),API(status,1,TY_VOID),
        API(alloc,1,TY_VOID+4),API(release,1,TY_VOID),API(ticks,0,TY_INT),API(hz,0,TY_INT),
        API(seconds,0,TY_INT),API(clock,3,TY_VOID),API(beep,2,TY_VOID),
        API(file_read,3,TY_INT),API(file_write,3,TY_INT),API(file_delete,1,TY_INT),
        API(file_list,3,TY_INT),API(file_exists,1,TY_INT),API(mem_set,3,TY_VOID+4),
        API(mem_copy,3,TY_VOID+4),API(str_len,1,TY_INT),API(str_cmp,2,TY_INT),
        API(str_copy,3,TY_VOID),API(format,-3,TY_VOID),API(random,0,TY_INT),API(log,1,TY_VOID),API(lang,0,TY_INT),API(delta_ms,0,TY_INT)
#undef API
    };
    for(unsigned i=0;i<sizeof(list)/sizeof(list[0]);i++){
        int n=symbol(list[i].name,BUILTIN,list[i].type);
        symbols[n].argc=list[i].argc;symbols[n].address=list[i].offset;
    }
}
static void translation_unit(int pass) {
    type_pass=pass;anon_serial=0;
    while(token && !error_text) {
        if(accept(TYPEDEF)) {
            int base=parse_type();
            do {
                int t=pointer_type(base);char name[NAME_MAX];name_copy(name);
                if(token=='[' || token=='(') {fail("typedef supports object and pointer types only");break;}
                type_alias(name,t);
            }while(!error_text && accept(','));
            expect(';');continue;
        }
        if(accept(ENUM)) {
            if(token==ID) next();            /* optional tag: not retained */
            expect('{');
            int v=0;
            do {
                if(token!=ID){fail("expected enumerator name");break;}
                char nm[NAME_MAX]; name_copy(nm);
                if(accept('=')) {
                    if(token!=NUM){fail("enum value must be a number");break;}
                    v=(int)value; next();
                }
                if(pass==1) {
                    if(find_const(nm)>=0){fail("duplicate enumerator");break;}
                    if(nconst>=64){fail("too many enum constants");break;}
                    memcpy(consts[nconst].name,nm,NAME_MAX);
                    consts[nconst].value=v; nconst++;
                }
                v++;
            } while(!error_text && accept(','));
            expect('}'); expect(';');
            continue;
        }
        int base=parse_type();
        if(accept(';')) {if(!is_record(base))fail("expected declarator");continue;}
        do {
            int type=pointer_type(base);char name[NAME_MAX];name_copy(name);
            int s=find(name);
            if(accept('(')) {
                if(is_record(type))fail("struct return by value is unsupported");
                int argc=0, argtypes[ARG_MAX]; char argnames[ARG_MAX][NAME_MAX];
                if(token!=')')do{
                    if(argc>=ARG_MAX){fail("at most 8 parameters");break;}
                    int param_type=parse_type();
                    if(param_type==TY_VOID && token==')' && !argc)break;
                    argtypes[argc]=pointer_type(param_type);
                    if(is_record(argtypes[argc]))fail("struct parameter by value is unsupported");
                    name_copy(argnames[argc]);argc++;
                }while(!error_text && accept(','));
                expect(')');
                if(pass==1){
                    int previous = s >= 0;
                    if(s<0)s=symbol(name,FUNCTION,type);
                    if(symbols[s].kind!=FUNCTION || symbols[s].type!=type)fail("conflicting declaration");
                    if(previous && symbols[s].argc!=argc)fail("conflicting parameter count");
                    for(int i=0; previous && i<argc; i++)
                        if(symbols[s].args[i]!=argtypes[i])fail("conflicting parameter type");
                    symbols[s].argc=argc;
                    for(int i=0;i<argc;i++)symbols[s].args[i]=argtypes[i];
                }
                if(accept(';')) break;
                if(token!='{'){fail("expected function body");break;}
                if(pass==1){
                    if(symbols[s].defined)fail("function already defined");
                    symbols[s].defined=1;
                    int braces=0;
                    do {if(token=='{')braces++;if(token=='}')braces--;next();}while(token && braces && !error_text);
                    if(braces)fail("unterminated function");
                }else{
                    symbols[s].address=nc;nl=local_bytes=nloop=nb=0;return_type=type;
                    for(int i=0;i<argc;i++)local(argnames[i],argtypes[i],MCC_WORD*2+i*MCC_WORD);
                    byte(0x55);wide(1);byte(0x89);byte(0xE5);wide(1);byte(0x81);byte(0xEC);int frame=nc;imm(0);
                    in_function=1;statement();in_function=0;put32(code,frame,(u32)local_bytes);
                    byte(0x31);byte(0xC0);byte(0xC9);byte(0xC3);
                }
                break;
            } else {
                if(!type_bytes(type))fail("global has void or incomplete type");
                int count=array_count(type,DATA_MAX);
                if(pass==1){
                    if(s>=0)fail("name already declared");
                    else {
                        s=symbol(name,GLOBAL,type);
                        while((nd&(MCC_WORD-1)) && !error_text)reserve_data(1);
                        symbols[s].count=count;
                        symbols[s].address=reserve_data(count?count*type_bytes(type):is_record(type)?type_bytes(type):MCC_WORD);
                    }
                }
                if(accept('=')){
                    if(count || is_record(type)) {fail("aggregate initializers are not supported");return;}
                    int negative=accept('-');accept('+');
                    if(token==STR && is_pointer(type) && !negative){
                        if(pass==1){int at=string_data(literal,literal_len+1);fix(symbols[s].address,1,at,0,0);}
                        next();
                    }else{
                        if(token!=NUM)fail("global initializer must be a literal");
                        if(pass==1 && !error_text)put32(data,symbols[s].address,negative?0u-value:value);
                        next();
                    }
                }
                if(!accept(',')){expect(';');break;}
            }
        }while(!error_text);
    }
}
static void reset_lexer(const char *source){input=source;line=token_line=1;tokens=depth=0;next();}
const char *mcc_error(void){return error_text?error_text:"";}
int mcc_error_line(void){return error_line;}

int mcc_compile_target(const char *source,const char *title,u8 *output,u32 capacity,u32 *size,int mode){
    error_text=NULL;error_line=token_line=1;nc=nd=ns=nl=nf=nb=nloop=depth=0;
    if(size)*size=0;
    target_isolated=mode==1;
    if(mode!=0 && mode!=1){fail("invalid compiler target");return -1;}
    if(!source || !output || !size){fail("invalid compiler arguments");return -1;}
    u32 length=0;while(source[length] && length<=MCC_SOURCE_MAX)length++;
    if(length>MCC_SOURCE_MAX){fail("source limit (16000 bytes)");return -1;}
    source=preprocess(source);if(error_text)return -1;
    nrecords=nmembers=naliases=record_depth=in_function=0;
    nconst=0; ncont=0;
    reserve_data(MCC_TARGET64 ? 72 : 40); /* saved API + architecture-native descriptor */
    int title_len=0;while(title && title[title_len] && title_len<31)title_len++;
    int title_at=reserve_data(title_len+1);
    if(title_len)memcpy(data+title_at,title,(size_t)title_len);
    fix(MCC_WORD,1,title_at,0,0);put32(data,2*MCC_WORD,480);put32(data,2*MCC_WORD+4,300);
    builtins();reset_lexer(source);translation_unit(1);
    /* kapp_main(api): save API, return the generated application descriptor. */
    if (MCC_TARGET64) {
        address(0);wide(1);byte(0x89);byte(0x38); /* saved API = rdi */
    } else {
        byte(0x8B);byte(0x44);byte(0x24);byte(4);
        byte(0xA3);fix(nc,0,0,0,0);imm(0);
    }
    address(MCC_WORD);byte(0xC3);
    reset_lexer(source);translation_unit(2);
    static const struct{const char *name;int at,argc;} callbacks[]={
        {"open",16,0},{"draw",20,0},{"key",24,1},{"click",28,3},{"tick",32,0},{"close",36,0}
    };
    int has_entry=0;
    for(unsigned i=0;i<sizeof(callbacks)/sizeof(callbacks[0]);i++){
        int s=find(callbacks[i].name);
        if(s<0 && i==0)s=find("main");
        if(s<0)continue;
        if(symbols[s].kind!=FUNCTION || symbols[s].argc!=callbacks[i].argc)fail("invalid callback signature");
        int at = MCC_TARGET64 ? 24+(int)i*8 : callbacks[i].at;
        if (MCC_TARGET64) {
            /* SysV event handlers enter a private stack-argument function. */
            int wrapper = nc;
            for(int a=callbacks[i].argc-1;a>=0;a--) byte(a==0?0x57:a==1?0x56:0x52);
            byte(0xE8);fix(nc,0,s,1,1);imm(0);
            if(callbacks[i].argc){wide(1);byte(0x83);byte(0xC4);byte(callbacks[i].argc*8);}
            byte(0xC3);
            put32(data,at,KAPP_LOAD_BASE+(u32)wrapper);
        } else fix(at,1,s,1,0);
        if(i<=1)has_entry=1;
    }
    while((nc&(MCC_WORD-1)) && !error_text)byte(0x90);
    if(!has_entry)fail("define void draw(void) or int main(void)");
    for(int i=0;i<nf && !error_text;i++){
        fix_t *f=&fixes[i];u32 target;
        if(f->function){
            symbol_t *s=&symbols[f->target];
            if(!s->defined || s->address<0){fail("function declared but not defined");break;}
            target=KAPP_LOAD_BASE+(u32)s->address;
        }else target=KAPP_LOAD_BASE+(target_isolated?0x8000u:(u32)nc)+(u32)f->target;
        if(f->relative)target-=KAPP_LOAD_BASE+(u32)f->where+4;
        put32(f->in_data?data:code,f->where,target);
    }
    u32 text_bytes=0x6000u+sizeof(mcc_user_text),data_file=(text_bytes+15u)&~15u;
    u32 total=target_isolated?96u+data_file+(u32)nd:64u+(u32)nc+(u32)nd;
    if(total>capacity)fail("output buffer too small");
    if(error_text)return -1;
    if(target_isolated) {
        /* Same 24k code / 8k data budgets. Adapter is separate user RX text;
           program data has a fixed RW VA and adapter state/heap is zero BSS. */
        u32 header[24]={0};
        header[0]=0x5050414b;header[1]=(96u<<16)|2u;header[2]=4;
        header[3]=1u|(MCC_TARGET64?256u:0u);header[4]=KAPP_LOAD_BASE;header[5]=MCC_USER_ENTRY;
        header[6]=total-96;header[7]=MCC_USER_END-0x8000u-(u32)nd;
        if(title_len)memcpy((u8 *)header+32,title,(size_t)title_len);
        header[16]=text_bytes;header[17]=0x8000;header[18]=data_file;header[19]=(u32)nd;
        header[20]=header[7];header[21]=16384;header[22]=1;
        memset(output,0,total);memcpy(output,header,96);memcpy(output+96,code,(size_t)nc);
        memcpy(output+96+0x6000,mcc_user_text,sizeof(mcc_user_text));
        memcpy(output+96+data_file,data,(size_t)nd);*size=total;return 0;
    }
    kapp_header_t header;
    memset(&header,0,sizeof(header));memcpy(header.magic,"KAPP",4);
    header.version=KAPP_FORMAT_VERSION;header.header_size=64;header.api_version=KV_API_VERSION;
    header.flags=KAPP_FLAG_WINDOW | (MCC_TARGET64 ? KAPP_FLAG_ARCH64 : 0);header.load_base=header.entry=KAPP_LOAD_BASE;
    header.code_size=(u32)nc+(u32)nd;
    if(title_len)memcpy(header.name,title,(size_t)title_len);
    memcpy(output,&header,64);memcpy(output+64,code,(size_t)nc);memcpy(output+64+nc,data,(size_t)nd);
    *size=total;return 0;
}

int mcc_compile(const char *source,const char *title,u8 *output,u32 capacity,u32 *size) {
    return mcc_compile_target(source,title,output,capacity,size,0);
}
