;; Negative fixture: stores out of bounds, so every call traps. The host must
;; degrade to passthrough and retire the instance.
(module
  (memory (export "memory") 1)
  (func (export "process") (param i32 i32 i32)
    (f32.store (i32.const 2147483644) (f32.const 1.0))))
