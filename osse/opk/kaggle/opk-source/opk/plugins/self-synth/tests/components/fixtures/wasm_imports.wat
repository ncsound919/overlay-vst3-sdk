;; Negative fixture: declares a host import, so the sandbox gate must reject it.
(module
  (import "env" "abort" (func))
  (memory (export "memory") 1)
  (func (export "process") (param i32 i32 i32)))
