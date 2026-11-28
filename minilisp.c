/*
 * minilisp.c - a tiny Lisp interpreter in ~400 lines of C.
 *
 * Features: integers, symbols, lists, quote, if/cond/and/or, define,
 * lambda (real closures), let, set!, begin, proper tail-call optimization,
 * a prelude written in Lisp (map, filter, fold, ...), and a REPL.
 *
 * Memory: objects are never freed (no GC) - fine for scripts, a fun
 * exercise to add a mark-and-sweep collector.
 *
 * Build:  cc -O2 -Wall -Wextra -o minilisp minilisp.c
 * Run:    ./minilisp            (REPL)
 *         ./minilisp demo.lisp  (run a file)
 */
#include <ctype.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------- object model ---------- */

typedef struct Obj Obj;
typedef Obj *(*PrimFn)(Obj *);
enum Type { T_INT, T_SYM, T_CONS, T_PRIM, T_FN };

struct Obj {
    enum Type type;
    union {
        long num;
        struct { char *name; Obj *next; } sym;
        struct { Obj *car, *cdr; } cons;
        PrimFn prim;
        struct { Obj *params, *body, *env; } fn;
    } u;
};

static Obj nil_obj = { T_SYM, { .sym = { "nil", NULL } } };
static Obj t_obj   = { T_SYM, { .sym = { "t", NULL } } };
#define NIL (&nil_obj)
#define T   (&t_obj)
#define CAR(x) ((x)->u.cons.car)
#define CDR(x) ((x)->u.cons.cdr)

static Obj *symtab = NULL;
static Obj *S_quote, *S_if, *S_define, *S_lambda, *S_let, *S_begin,
           *S_cond, *S_else, *S_set, *S_and, *S_or;
static Obj *global;

/* ---------- errors ---------- */

static jmp_buf on_err;

__attribute__((noreturn))
static void err(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("error: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    longjmp(on_err, 1);
}

/* ---------- allocation & constructors ---------- */

static Obj *alloc(enum Type t) {
    Obj *o = malloc(sizeof *o);
    if (!o) { perror("malloc"); exit(1); }
    o->type = t;
    return o;
}

static Obj *mkint(long n) { Obj *o = alloc(T_INT); o->u.num = n; return o; }

static Obj *cons(Obj *a, Obj *d) {
    Obj *o = alloc(T_CONS);
    CAR(o) = a;
    CDR(o) = d;
    return o;
}

static Obj *mkfn(Obj *params, Obj *body, Obj *env) {
    Obj *o = alloc(T_FN);
    o->u.fn.params = params;
    o->u.fn.body = body;
    o->u.fn.env = env;
    return o;
}

static Obj *intern(const char *name) {
    if (!strcmp(name, "nil")) return NIL;
    if (!strcmp(name, "t")) return T;
    for (Obj *s = symtab; s; s = s->u.sym.next)
        if (!strcmp(s->u.sym.name, name)) return s;
    Obj *s = alloc(T_SYM);
    s->u.sym.name = strdup(name);
    s->u.sym.next = symtab;
    symtab = s;
    return s;
}

/* safe accessors for use in special forms and primitives */
static Obj *car(Obj *x) {
    if (x == NIL) return NIL;
    if (x->type != T_CONS) err("car: not a list");
    return CAR(x);
}
static Obj *cdr(Obj *x) {
    if (x == NIL) return NIL;
    if (x->type != T_CONS) err("cdr: not a list");
    return CDR(x);
}

/* ---------- reader ---------- */

static FILE *in;

static void skip_ws(void) {
    for (;;) {
        int c = getc(in);
        if (c == ';') { while ((c = getc(in)) != '\n' && c != EOF) ; }
        else if (c == EOF || !isspace(c)) { if (c != EOF) ungetc(c, in); return; }
    }
}

static Obj *read_obj(void);

static Obj *read_list(void) {
    skip_ws();
    int c = getc(in);
    if (c == EOF) err("unexpected EOF in list");
    if (c == ')') return NIL;
    ungetc(c, in);
    Obj *head = read_obj();
    return cons(head, read_list());
}

static Obj *read_obj(void) {
    skip_ws();
    int c = getc(in);
    if (c == EOF) return NULL;
    if (c == '(') return read_list();
    if (c == ')') err("unexpected )");
    if (c == '\'') {
        Obj *q = read_obj();
        if (!q) err("quote needs an argument");
        return cons(S_quote, cons(q, NIL));
    }
    char buf[64];
    int n = 0;
    buf[n++] = (char)c;
    while ((c = getc(in)) != EOF && !isspace(c) && c != '(' && c != ')')
        if (n < 63) buf[n++] = (char)c;
    if (c != EOF) ungetc(c, in);
    buf[n] = 0;
    char *end;
    long v = strtol(buf, &end, 10);
    if (end != buf && *end == 0) return mkint(v);
    return intern(buf);
}

/* ---------- printer ---------- */

static void print_obj(Obj *x, FILE *o) {
    switch (x->type) {
    case T_INT:  fprintf(o, "%ld", x->u.num); break;
    case T_SYM:  fputs(x == NIL ? "()" : x->u.sym.name, o); break;
    case T_PRIM: fputs("#<primitive>", o); break;
    case T_FN:   fputs("#<lambda>", o); break;
    case T_CONS:
        fputc('(', o);
        for (;;) {
            print_obj(CAR(x), o);
            x = CDR(x);
            if (x == NIL) break;
            if (x->type != T_CONS) { fputs(" . ", o); print_obj(x, o); break; }
            fputc(' ', o);
        }
        fputc(')', o);
        break;
    }
}

/* ---------- environments ----------
 * An environment is a list of frames; each frame is an alist of
 * (symbol . value) pairs. The innermost frame is first.            */

static Obj *lookup(Obj *sym, Obj *env) {
    for (Obj *e = env; e != NIL; e = CDR(e))
        for (Obj *f = CAR(e); f != NIL; f = CDR(f))
            if (CAR(CAR(f)) == sym) return CAR(f);
    return NULL;
}

static void define_in(Obj *env, Obj *sym, Obj *val) {
    for (Obj *f = CAR(env); f != NIL; f = CDR(f))
        if (CAR(CAR(f)) == sym) { CDR(CAR(f)) = val; return; }
    CAR(env) = cons(cons(sym, val), CAR(env));
}

/* ---------- evaluator ---------- */

static Obj *eval(Obj *x, Obj *env);

/* Evaluate all but the last expression of a body; return the last one
 * unevaluated so the caller can loop on it (tail call). */
static Obj *seq_prefix(Obj *body, Obj *env) {
    if (body == NIL) return NIL;
    while (CDR(body) != NIL) { eval(CAR(body), env); body = CDR(body); }
    return CAR(body);
}

static Obj *eval(Obj *x, Obj *env) {
    for (;;) {
        if (x->type == T_SYM) {
            if (x == NIL || x == T) return x;
            Obj *b = lookup(x, env);
            if (!b) err("unbound variable: %s", x->u.sym.name);
            return CDR(b);
        }
        if (x->type != T_CONS) return x;

        Obj *op = CAR(x), *args = CDR(x);

        if (op == S_quote) return car(args);

        if (op == S_if) {
            x = (eval(car(args), env) != NIL) ? car(cdr(args)) : car(cdr(cdr(args)));
            continue;
        }
        if (op == S_define) {
            Obj *target = car(args);
            if (target->type == T_CONS) {           /* (define (f a b) body...) */
                Obj *name = CAR(target);
                define_in(env, name, mkfn(CDR(target), cdr(args), env));
                return name;
            }
            define_in(env, target, eval(car(cdr(args)), env));
            return target;
        }
        if (op == S_set) {
            Obj *b = lookup(car(args), env);
            if (!b) err("set!: unbound variable");
            return CDR(b) = eval(car(cdr(args)), env);
        }
        if (op == S_lambda) return mkfn(car(args), cdr(args), env);
        if (op == S_begin) { x = seq_prefix(args, env); continue; }
        if (op == S_let) {
            Obj *frame = NIL;
            for (Obj *b = car(args); b != NIL; b = CDR(b)) {
                Obj *bd = CAR(b);
                frame = cons(cons(car(bd), eval(car(cdr(bd)), env)), frame);
            }
            env = cons(frame, env);
            x = seq_prefix(cdr(args), env);
            continue;
        }
        if (op == S_cond) {
            Obj *hit = NULL;
            for (; args != NIL; args = CDR(args)) {
                Obj *clause = CAR(args);
                if (car(clause) == S_else || eval(car(clause), env) != NIL) { hit = clause; break; }
            }
            if (!hit) return NIL;
            x = cons(S_begin, cdr(hit));
            continue;
        }
        if (op == S_and) {
            if (args == NIL) return T;
            for (; CDR(args) != NIL; args = CDR(args))
                if (eval(CAR(args), env) == NIL) return NIL;
            x = CAR(args);
            continue;
        }
        if (op == S_or) {
            if (args == NIL) return NIL;
            for (; CDR(args) != NIL; args = CDR(args)) {
                Obj *v = eval(CAR(args), env);
                if (v != NIL) return v;
            }
            x = CAR(args);
            continue;
        }

        /* ordinary application */
        Obj *f = eval(op, env);
        Obj *head = NIL, *tail = NULL;
        for (Obj *a = args; a != NIL; a = CDR(a)) {
            Obj *cell = cons(eval(CAR(a), env), NIL);
            if (tail) CDR(tail) = cell; else head = cell;
            tail = cell;
        }
        if (f->type == T_PRIM) return f->u.prim(head);
        if (f->type != T_FN) err("not a function");

        Obj *frame = NIL, *p = f->u.fn.params, *a = head;
        for (; p != NIL && a != NIL; p = CDR(p), a = CDR(a))
            frame = cons(cons(CAR(p), CAR(a)), frame);
        if (p != NIL || a != NIL) err("wrong number of arguments");
        env = cons(frame, f->u.fn.env);
        x = seq_prefix(f->u.fn.body, env);   /* tail call: loop, don't recurse */
    }
}

/* ---------- primitives ---------- */

static long num(Obj *x) {
    if (x->type != T_INT) err("expected a number");
    return x->u.num;
}

static Obj *p_add(Obj *a) { long s = 0; for (; a != NIL; a = CDR(a)) s += num(CAR(a)); return mkint(s); }
static Obj *p_mul(Obj *a) { long s = 1; for (; a != NIL; a = CDR(a)) s *= num(CAR(a)); return mkint(s); }
static Obj *p_sub(Obj *a) {
    if (a == NIL) err("-: needs arguments");
    long s = num(CAR(a));
    if (CDR(a) == NIL) return mkint(-s);
    for (a = CDR(a); a != NIL; a = CDR(a)) s -= num(CAR(a));
    return mkint(s);
}
static Obj *p_div(Obj *a) {
    long x = num(car(a)), y = num(car(cdr(a)));
    if (y == 0) err("division by zero");
    return mkint(x / y);
}
static Obj *p_mod(Obj *a) {
    long x = num(car(a)), y = num(car(cdr(a)));
    if (y == 0) err("division by zero");
    return mkint(x % y);
}

#define CMP(name, op) \
    static Obj *name(Obj *a) { return num(car(a)) op num(car(cdr(a))) ? T : NIL; }
CMP(p_lt, <) CMP(p_gt, >) CMP(p_le, <=) CMP(p_ge, >=) CMP(p_numeq, ==)

static Obj *p_eq(Obj *a) {
    Obj *x = car(a), *y = car(cdr(a));
    if (x == y) return T;
    return (x->type == T_INT && y->type == T_INT && x->u.num == y->u.num) ? T : NIL;
}
static Obj *p_cons(Obj *a) { return cons(car(a), car(cdr(a))); }
static Obj *p_car(Obj *a)  { return car(car(a)); }
static Obj *p_cdr(Obj *a)  { return cdr(car(a)); }
static Obj *p_list(Obj *a) { return a; }   /* args list is already fresh */
static Obj *p_null(Obj *a) { return car(a) == NIL ? T : NIL; }
static Obj *p_atom(Obj *a) { return car(a)->type != T_CONS ? T : NIL; }
static Obj *p_print(Obj *a) {
    for (; a != NIL; a = CDR(a)) {
        print_obj(CAR(a), stdout);
        if (CDR(a) != NIL) putchar(' ');
    }
    putchar('\n');
    return NIL;
}

static void def_prim(const char *name, PrimFn fn) {
    Obj *p = alloc(T_PRIM);
    p->u.prim = fn;
    define_in(global, intern(name), p);
}

/* ---------- prelude (written in Lisp itself) ---------- */

static const char *PRELUDE =
    "(define (map f l) (if (null? l) '() (cons (f (car l)) (map f (cdr l)))))\n"
    "(define (filter p l)\n"
    "  (cond ((null? l) '())\n"
    "        ((p (car l)) (cons (car l) (filter p (cdr l))))\n"
    "        (t (filter p (cdr l)))))\n"
    "(define (fold f acc l) (if (null? l) acc (fold f (f acc (car l)) (cdr l))))\n"
    "(define (length l) (fold (lambda (n x) (+ n 1)) 0 l))\n"
    "(define (append a b) (if (null? a) b (cons (car a) (append (cdr a) b))))\n"
    "(define (reverse l) (fold (lambda (acc x) (cons x acc)) '() l))\n"
    "(define (not x) (if x nil t))\n";

/* ---------- driver ---------- */

static int run(FILE *f, int interactive) {
    in = f;
    for (;;) {
        if (setjmp(on_err)) {
            if (!interactive) return 1;
            /* REPL: discard the rest of the bad line and carry on */
            int c;
            while ((c = getc(in)) != '\n' && c != EOF) ;
        }
        if (interactive) { fputs("> ", stdout); fflush(stdout); }
        Obj *x = read_obj();
        if (!x) break;
        Obj *v = eval(x, global);
        if (interactive) { print_obj(v, stdout); putchar('\n'); }
    }
    return 0;
}

int main(int argc, char **argv) {
    S_quote = intern("quote");   S_if = intern("if");
    S_define = intern("define"); S_lambda = intern("lambda");
    S_let = intern("let");       S_begin = intern("begin");
    S_cond = intern("cond");     S_else = intern("else");
    S_set = intern("set!");      S_and = intern("and");
    S_or = intern("or");

    global = cons(NIL, NIL);
    def_prim("+", p_add);   def_prim("-", p_sub);   def_prim("*", p_mul);
    def_prim("/", p_div);   def_prim("mod", p_mod);
    def_prim("<", p_lt);    def_prim(">", p_gt);    def_prim("<=", p_le);
    def_prim(">=", p_ge);   def_prim("=", p_numeq); def_prim("eq?", p_eq);
    def_prim("cons", p_cons); def_prim("car", p_car); def_prim("cdr", p_cdr);
    def_prim("list", p_list); def_prim("null?", p_null);
    def_prim("atom?", p_atom); def_prim("print", p_print);

    FILE *pre = fmemopen((void *)PRELUDE, strlen(PRELUDE), "r");
    if (!pre || run(pre, 0)) { fputs("prelude failed\n", stderr); return 1; }
    fclose(pre);

    if (argc > 1) {
        FILE *f = fopen(argv[1], "r");
        if (!f) { perror(argv[1]); return 1; }
        return run(f, 0);
    }
    int tty = isatty(STDIN_FILENO);
    if (tty) puts("minilisp - Ctrl-D to exit");
    return run(stdin, tty);
}
