// `where A == B`: a type one side names is the other (`l.out` a Bool, `R.Bound` an Int); a
// candidate whose extension's requirement does not hold on what it is a member of is none
// (`b.g()`: S2's A is a String, only the plain extension's g)
protocol P { associatedtype Output; var out: Output { get } }
struct C<L: P> where L.Output == Bool {
  func f(_ l: L) { _ = l.out.nothing }
}
func h<R: RangeExpression>(_ r: R) where R.Bound == Int { _ = r.relative(to: 0..<10).nothing }
protocol Q { associatedtype A }
struct S1: Q { typealias A = Int }
struct S2: Q { typealias A = String }
extension Q where A == Int { func g() -> Int { 0 } }
extension Q { func g() -> String { "" } }
func t(b: S2) { _ = b.g().nothing }
