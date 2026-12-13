func g<C: Collection>(_ c: C) {
  let n: String = c.indices.count
  let a = c.indices.lazy
  let b = c.indices.lazy.map { ($0, 1) }
}
func h<C: Collection>(_ c: C) where C.Indices == Range<Int> {
  let r: Range<Int> = c.indices
}
