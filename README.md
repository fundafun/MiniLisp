# minilisp

A tiny Lisp interpreter in about 400 lines of C. No dependencies beyond a C compiler and a POSIX libc.

## Build and run

```
cc -O2 -Wall -Wextra -o minilisp minilisp.c
./minilisp              # interactive REPL
./minilisp demo.lisp    # run a script
echo '(print (+ 1 2))' | ./minilisp
```

In the REPL, errors are reported and the session continues. When running a file or piped input, the first error stops the program with exit code 1.

## The language

**Values:** integers (`long`), symbols, lists, functions. `nil` (also written `()`) is the empty list and the only false value; `t` is the canonical true value. Everything else is true.

**Special forms**

| Form | Meaning |
|------|---------|
| `(quote x)` or `'x` | return `x` unevaluated |
| `(if test then else)` | conditional (`else` is optional) |
| `(cond (test expr...) ... (else expr...))` | multi-way conditional |
| `(and a b ...)`, `(or a b ...)` | short-circuiting |
| `(define name expr)` | bind a variable |
| `(define (f a b) body...)` | define a function |
| `(lambda (a b) body...)` | anonymous function (a real closure) |
| `(let ((x 1) (y 2)) body...)` | local bindings |
| `(set! name expr)` | mutate an existing binding |
| `(begin expr...)` | evaluate in order, return the last |

**Primitives:** `+ - * / mod < > <= >= = eq? cons car cdr list null? atom? print`

**Prelude (written in Lisp):** `map filter fold length append reverse not`

`print` writes its arguments separated by spaces, followed by a newline.

## Example

```lisp
(define (make-counter)
  (let ((n 0))
    (lambda () (set! n (+ n 1)) n)))

(define c (make-counter))
(c) (c)
(print (c))                    ; 3

(define (loop i acc)
  (if (= i 0) acc (loop (- i 1) (+ acc i))))
(print (loop 100000 0))        ; 5000050000, no stack growth
```

## How it works

- **Objects** are a tagged union (`Obj`) of int, symbol, cons cell, primitive, or function. Symbols are interned in a linked list, so symbol comparison is pointer comparison.
- **Reader** is a small recursive-descent parser over a `FILE *`.
- **Environments** are lists of frames; each frame is an association list of `(symbol . value)`. A closure captures the environment it was created in.
- **Evaluator** is a `for(;;)` loop. `if`, `cond`, `begin`, `let`, `and`, `or` and function calls in tail position replace `x` and `env` and `continue` instead of recursing, which gives proper tail-call optimization.
- **Errors** use `setjmp`/`longjmp` so the REPL can recover.
- **Prelude** is a string of Lisp source parsed at startup with `fmemopen`.

## Limitations

- No garbage collector: objects are never freed. Fine for scripts, but a long loop will keep consuming memory (roughly 200 bytes per iteration of a simple function).
- Non-tail recursion uses the C stack, so very deep recursion (hundreds of thousands of frames) will crash.
- No strings, floats, dotted-pair syntax, macros, or variadic lambdas.
- Symbols longer than 63 characters are truncated.

## Ideas for extending it

1. Mark-and-sweep garbage collector.
2. String and float types.
3. Variadic parameters and `apply`.
4. `defmacro`.
5. Compile to bytecode and write a small VM.
