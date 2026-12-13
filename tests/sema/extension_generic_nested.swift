// A type parameter of the type an extension extends is seen in the extension and in its where
// clause, before a type of the same name at the top (`Key` of Dictionary.Keys, T of Box,
// Base of Wrap); a constraint it is declared with holds there too (`Base: Sequence`)
struct T {}
struct Key {}
struct Box<T> { var v: T }
struct Wrap<Base: Sequence> { var base: Base }
extension Box {
  func pair() -> (T, T) { (v, v) }
}
extension Box where T: Equatable {
  func same(_ o: T) -> Bool { v == o }
}
extension Dictionary.Keys {
  var firstKey: Key? { first }
}
extension Wrap {
  func first() -> Base.Element? { base.first(where: { _ in true }) }
  struct Iter {
    var iterator: Base.Iterator
    mutating func step() -> Base.Element? { iterator.next() }
  }
}
let a: String = Box(v: 1).pair()
let b: String = Box(v: 1).same(2)
let keys = ["a": 1].keys
let c: String = keys.firstKey
let d: String = Wrap(base: [1]).first()
