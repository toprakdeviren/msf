func use() -> Int {
  let s: S = make(2)
  return s.twice() + Swift.min(s.n, 3)
}
