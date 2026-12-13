// A nested type named bare inside a generic one (`_storage: _Storage` in `struct St<Bound>`)
// has its outer type's parameters: `St<Int>(_storage: .singleRange(r))` takes a Range<Int>
struct St<Bound: Comparable> {
  enum _Storage { case empty, singleRange(Range<Bound>), variadic([Range<Bound>]) }
  var _storage: _Storage
}
func mk(_ ranges: [Range<Int>]) -> St<Int> {
  if ranges.isEmpty { return St<Int>(_storage: .empty) }
  if ranges.count == 1 { return St<Int>(_storage: .singleRange(ranges[0])) }
  return St<Int>(_storage: .variadic(ranges))
}
