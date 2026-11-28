; recursion
(define (fact n) (if (< n 2) 1 (* n (fact (- n 1)))))
(print 'fact-of-20 (fact 20))

(define (fib n) (if (< n 2) n (+ (fib (- n 1)) (fib (- n 2)))))
(print 'fib-of-22 (fib 22))

; higher-order functions
(define (range a b) (if (> a b) '() (cons a (range (+ a 1) b))))
(print 'squares (map (lambda (x) (* x x)) (range 1 10)))

; primes, with an inner define
(define (prime? n)
  (define (check d)
    (cond ((> (* d d) n) t)
          ((= (mod n d) 0) nil)
          (t (check (+ d 1)))))
  (and (> n 1) (check 2)))
(print 'primes (filter prime? (range 1 60)))

; closures with private mutable state
(define (make-counter)
  (let ((n 0))
    (lambda () (set! n (+ n 1)) n)))
(define c1 (make-counter))
(define c2 (make-counter))
(c1) (c1)
(print 'counters (c1) (c2))

; quicksort
(define (qsort l)
  (if (null? l) '()
      (let ((p (car l)) (rest (cdr l)))
        (append (qsort (filter (lambda (x) (< x p)) rest))
                (cons p (qsort (filter (lambda (x) (>= x p)) rest)))))))
(print 'sorted (qsort '(33 4 15 8 42 16 23 7)))
(print 'reversed (reverse '(1 2 3 4 5)) 'length (length '(a b c d)))

; tail-call optimization: 100k iterations without blowing the C stack
(define (loop i acc) (if (= i 0) acc (loop (- i 1) (+ acc i))))
(print 'sum-1-to-100000 (loop 100000 0))
