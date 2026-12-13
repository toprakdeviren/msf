// A nested type of the same last name as a top-level one (`PX.Range`, `Range`): `Range` alone
// may be either, so `Range<Int>.Element` is not followed by its alias (`Element = Bound`); its
// dotted name `Range.Element`, an alias, is not a type of its own either. Not known: the
// subscript is not the range one (`ArraySlice<N>` has no member 'units').
enum PX { struct Range<L, R> {} }
final class N { var units: [UInt16] = []; var keys: [N] = [] }
func emit(_ n: N) {
  let order = (0..<n.keys.count).sorted { n.keys[$0].units.count < n.keys[$1].units.count }
  for i in order { _ = n.keys[i].units }
}
