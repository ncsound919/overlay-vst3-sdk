;; Halving-gain component fixture. Source of truth for the bytes embedded in
;; components_test.cpp (regenerate with: python -m pip install wabt).
(module
  (memory (export "memory") 1)
  (func (export "process") (param $left i32) (param $right i32) (param $frames i32)
    (local $i i32)
    (local.set $i (i32.const 0))
    (block $done
      (loop $next
        (br_if $done (i32.ge_u (local.get $i) (local.get $frames)))
        (f32.store
          (i32.add (local.get $left) (i32.mul (local.get $i) (i32.const 4)))
          (f32.mul
            (f32.load (i32.add (local.get $left) (i32.mul (local.get $i) (i32.const 4))))
            (f32.const 0.5)))
        (f32.store
          (i32.add (local.get $right) (i32.mul (local.get $i) (i32.const 4)))
          (f32.mul
            (f32.load (i32.add (local.get $right) (i32.mul (local.get $i) (i32.const 4))))
            (f32.const 0.5)))
        (local.set $i (i32.add (local.get $i) (i32.const 1)))
        (br $next)))))
