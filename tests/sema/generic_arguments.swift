// A value of a generic type where the same type of other arguments is: swiftc says it is not
// converted (`cannot assign value …` for a binding and an assignment, the place's own wording
// elsewhere). A collection's, an optional's arguments convert one by one; a class, a struct, a
// protocol's are not changed by it (`B<S>` is no `B<any P>`).
protocol P {}
struct S: P {}
class C {}
class D: C {}
struct B<A> { var a: A? = nil }
final class Box<T> { var value: T? = nil }
func takeInt(_ b: B<Int>) {}
func takeInts(_ xs: [Int]) {}
func make() -> B<Int> { B<Int>() }
func wrong(_ b: B<Int>) -> B<String> { return b }
func wrongBox(_ box: Box<Int>) -> Box<String> { box }
func test(_ b: B<Int>, _ xs: [String], _ o: Int?, _ box: Box<Int>) {
  var target = B<String>()
  var texts = [String]()
  var name: String? = nil
  let _: B<String> = b
  let _: [Int] = xs
  let _: Set<Int> = Set<String>()
  let _: Box<String> = box
  let _: B<Any> = b
  let _: B<any P> = B<S>()
  let _: B<C> = B<D>()
  let _: B<Int?> = b
  let _: String? = o
  let _: B<String>? = b
  target = b
  target = make()
  texts = xs
  name = o
  takeInt(B<String>())
  takeInts(xs)
  let _: [B<String>] = [b]
  let _: [String: B<String>] = ["a": b]
  _ = (target, texts, name)
}
func accepted(_ ds: [D], _ ss: [S], _ ints: [Int], _ dd: [String: D], _ b: B<Int>) {
  let _: [C] = ds
  let _: [P] = ss
  let _: [Any] = ints
  let _: [Int?] = ints
  let _: [String: C] = dd
  let _: Set<AnyHashable> = Set(ints)
  let _: [[Any]] = [ints]
  let _: B<Int> = b
  let _: B<Int>? = b
  let _: B<Optional<Int>> = B<Int?>()
  takeInt(B(a: 1))
}
