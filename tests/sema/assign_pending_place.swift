// A choice made in the round its place is (`r.d = digs.reversed()`: r.d chosen just before):
// the place, known by then, what its result is expected to be (`rank results`): Sequence's
// `reversed() -> [Element]`, not BidirectionalCollection's ReversedCollection.
struct Q { var d: [UInt8] = [] }
func f(_ digs: [UInt8]) -> Q {
  var r = Q(); r.d = digs.reversed()
  return r
}
