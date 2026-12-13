// Regression tests for ASF clusters K1, K2, and K3.

protocol MyCol {
  associatedtype Element
  var firstItem: Element? { get }
}

extension MyCol {
  var firstItem: Element? { nil }
}

struct MyBox<WrappedElement>: MyCol {
  typealias Element = WrappedElement?
  var storage: [WrappedElement?]

  var pairFirst: WrappedElement?? {
    return firstItem
  }

  subscript(i: Int) -> MyBox<WrappedElement> {
    get { self }
    set { storage = newValue.storage }
  }
}

protocol MyPub {
  associatedtype Output
  associatedtype Failure
}

enum MyResult<Success, Failure> {
  struct Publisher: MyPub {
    typealias Output = Success
    let result: MyResult<Success, Failure>
  }
}

extension MyResult.Publisher where Success == Void {
  init(_ value: Failure) {
    self.init(result: .init_dummy(value))
  }
}

extension MyResult {
  static func init_dummy(_ f: Failure) -> MyResult<Success, Failure> {
    fatalError()
  }
}

enum Namespace {
  struct Seq<Elements, Failure> {
    let elements: Elements
  }
}

func readSeq<Elements, Failure>(_ s: Namespace.Seq<Elements, Failure>) -> Elements {
  let e = s.elements
  return e
}

func checkLang(_ lang: String) -> Bool {
  return ["en", "de", "fr", "tr"].contains(lang)
}
