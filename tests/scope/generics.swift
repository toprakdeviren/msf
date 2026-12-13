// generic substitution: a member's type that is a parameter of its type is the argument the
// value's type has for it (`Box<Point>`'s value is a Point); in arguments too, through an
// extension, a constraint until an argument is known, an element of a sequence
struct Point { var x: Int }
protocol Shape { var area: Int { get } }
struct Box<T> { var value: T; var items: [T] }
struct Pair<A, B> { var first: A; var second: B }
extension Box { func get() -> T { value } }
struct Holder<S: Shape> { var shape: S }
struct List<Element>: Sequence {
  func makeIterator() -> IndexingIterator<[Element]> { fatalError() }
}
func use(b: Box<Point>, p: Pair<Int, Point>, n: Box<Box<Point>>, h: Holder<Square>, l: List<Point>) {
  _ = b.value.x
  _ = b.get().x
  _ = p.second.x
  _ = n.value.value.x
  _ = h.shape.area
  let made = Box<Point>(value: Point(x: 1), items: [])
  _ = made.value.x
  for q in l { _ = q.x }
}
struct Square: Shape { var area: Int { 1 } }
func constrained<S: Shape>(_ s: Holder<S>) { _ = s.shape.area }
