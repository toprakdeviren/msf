import Foundation

class GenericSuper<T> {
  var v: T
  init(_ v: T) { self.v = v }
}

class ConcreteSub: GenericSuper<String> {
  func readImplicitSelf() -> String {
    v
  }
}

final class IntBuffer: ManagedBuffer<Int, Int> {
  func currentHeader() -> Int {
    header
  }
}

class ImplicitInitClass {
  var count = 0
  convenience init(extra: Int) {
    self.init()
    count = extra
  }
}

protocol BatchContainer {
  mutating func encode<T: Sequence>(contentsOf sequence: T)
}

struct ConcreteBatchContainer: BatchContainer {
  mutating func encode<T: Sequence>(contentsOf sequence: T) {}
  mutating func encode<T: Sequence>(contentsOf sequence: T) where T.Element == Bool {}
  mutating func encode<T: Sequence>(contentsOf sequence: T) where T.Element == Int {}
}

protocol IndexedView {
  associatedtype Index
  associatedtype Element
  var startIndex: Index { get }
  subscript(position: Index) -> Element { get }
}

struct OuterText {
  struct Index: Equatable {}
  struct CharView: IndexedView {
    var startIndex: OuterText.Index { OuterText.Index() }
    subscript(position: OuterText.Index) -> Character { "a" }
    subscript(bounds: Range<OuterText.Index>) -> Int { 0 }
  }
}
