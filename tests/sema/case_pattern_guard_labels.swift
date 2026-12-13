// A case pattern with a guard (`case .comp(let a, let b) where !ok:`, its item a node of its
// own) leaves its labels out as one without does
indirect enum N { case comp(fg: N, bg: N), clamped(base: N), leaf }
func f(_ n: N, _ ok: Bool) -> Int {
  switch n {
  case .comp(let a, let b) where !ok: _ = a; _ = b; return 1
  case .clamped(let b) where ok: _ = b; return 2
  case .comp(let a, let b): _ = a; _ = b; return 3
  default: return 0
  }
}
