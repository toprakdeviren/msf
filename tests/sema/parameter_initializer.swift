// A type parameter called (`T(exactly: mant)`, `func f<T: FixedWidthInteger>`): T itself, its
// initializers its constraints'; `0 - v` then a T.
func f<T: FixedWidthInteger>(_ mant: UInt64, _ neg: Bool) throws -> T {
  guard let v = T(exactly: mant) else { throw CocoaErr() }
  if neg { return 0 - v }
  return v
}
struct CocoaErr: Error {}
