protocol Shape { var area: Double { get }; func scaled(by f: Double) -> Self; init(unit: Double) }
extension Shape { func describe() -> String { "\(area)" } }
struct Sq: Shape {
  var side: Double
  var area: Double { side * side }
  func scaled(by f: Double) -> Sq { Sq(side: side * f) }
  init(unit: Double) { side = unit }
  init(side: Double) { self.side = side }
}
enum Color: Int, Equatable { case red, green }
struct Bag: Sequence {
  var items: [Int]
  func makeIterator() -> IndexingIterator<[Int]> { items.makeIterator() }
}
struct P: Hashable { var x: Int }
