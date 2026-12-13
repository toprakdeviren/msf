// A type parameter's associated type written in a result (`[SegmentOfResult.Element]` of flatMap,
// `[S.Element]`) is that parameter's, not an `Element` of the receiver; `Zip2Sequence`'s alias
// `(Sequence1.Element, Sequence2.Element)` is read once its arguments' literals are Int.
let ints: [Int] = []
let pairs: [(Int, Int)] = []
let a = ints.flatMap { (x: Int) in repeatElement("s", count: x) }
let b = pairs.flatMap { (p: (Int, Int)) in [p.0] }
func elements<S: Sequence>(_ s: S) -> [S.Element] { [] }
let c = elements(["s"])
let a1: Int = a
let b1: Int = b
let c1: Int = c
let d = zip([1], [2]).map { p, n in n.missing }
