// `reversed()` where its place is known later: an argument of a call not chosen yet (the call
// first: `specialized` does not decide before its place), a conditional where an `[T]` is (the
// place through a few conversions): Sequence's `[Element]`, not ReversedCollection.
func kw(intDigits: [UInt8], fracDigits: [UInt8]) -> Int { 0 }
final class E { init(_items: [Any]) {} }
func f(_ digs: [UInt8], _ a: [Int], _ rev: Bool) -> Int {
  let e = E(_items: a.reversed())
  _ = e
  let segs = [(1, 2, 3, 4)]
  let order: [(Int, Int, Int, Int)] = rev ? segs.reversed() : segs
  return kw(intDigits: digs.reversed(), fracDigits: []) + order.count
}
