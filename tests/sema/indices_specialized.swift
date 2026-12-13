// `indices` of an array: the extension under `Self.Indices == Range<Self.Index>` over the
// protocol's own requirement of it (one owner, more requirements: more specialized), not a guess.
let arr = [1, 2]
let q: Range<Int> = arr.indices
func f(_ a: [Int]) {
  let c: Range<Int> = a.indices
  let d: String = a.indices
}
