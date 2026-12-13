;; Negative fixture: self-contained but exports no "process" function.
(module
  (memory (export "memory") 1)
  (func (export "other") (param i32 i32 i32)))
