// A candidate's own type parameter named like an associated type (`Element`, `Index`) is its own,
// not the associated type of what it is a member of
extension Sequence {
  func wrap<Element>(_ e: Element) -> [Element] { [e] }
}
extension Collection {
  func at<Index>(_ i: Index) -> Index { i }
}
let a: [String] = [1, 2].wrap("a")
let b: [Int] = [1, 2].wrap("a")
let c: Int = [1, 2].at(3)
