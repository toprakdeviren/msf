// Regression tests for ASF clusters K4 and K5.

// 1. Dynamic Self static call with class generic param matching protocol associatedtype
protocol SubProto {
  associatedtype Failure: Error
}
struct Comp<F: Error> {}
final class AsyncInner<Output, Failure: Error>: SubProto {
  func handle(_ c: Comp<Failure>) {
    Self.deliver(c)
  }
  static func deliver(_ c: Comp<Failure>) {}
}

// 2. Unqualified nested type with associated type inside extension
enum Pubs {}
protocol PubProto {
  associatedtype Output
  associatedtype Failure: Error
}
extension Pubs {
  struct Strat<F: Error> {}
  struct Buf<Upstream: PubProto>: PubProto {
    typealias Output = Upstream.Output
    typealias Failure = Upstream.Failure
    init(upstream: Upstream, whenFull: Strat<Buf<Upstream>.Failure>) {}
  }
}
extension PubProto {
  func makeBuf(_ s: Pubs.Strat<Self.Failure>) -> Pubs.Buf<Self> {
    Pubs.Buf(upstream: self, whenFull: s)
  }
}

// 3. Nested typealias to dependent member in extension return type
protocol OptCol {
  associatedtype Wrapped
}
struct FilledCol<Base: OptCol> {
  typealias Element = Base.Wrapped
  var item: Base.Wrapped
}
extension FilledCol {
  func take(_ x: Base.Wrapped) -> Element { x }
}

// 4. IUO pointer arithmetic with Strideable '+'
func ptrAdd(_ p: UnsafePointer<UInt8>!) -> UnsafePointer<UInt8> {
  return p + 1
}

// 5. Generic param named 'Element' on RandomAccessCollection with inferred subscript witness
struct SecItem<E, T> {
  func find(_ p: (E) -> Bool) -> Int? { nil }
}
struct SecList<Element, Title>: RandomAccessCollection {
  var list: [SecItem<Element, Title>] = []
  typealias Index = Int
  var startIndex: Int { 0 }
  var endIndex: Int { list.count }
  subscript(position: Int) -> SecItem<Element, Title> { list[position] }
}
func scanSections<Element, Title>(_ sections: SecList<Element, Title>) {
  for (_, sec) in sections.enumerated() {
    _ = sec.find { _ in true }
  }
}

// 6. Nested generic enum inside generic class (outer type arg propagation)
enum SRoot {
  final class Idx<T> {
    enum Kinds<P> {
      case binary([P])
    }
    let items: [Kinds<T>]
    init(_ xs: [[T]]) {
      self.items = xs.map { Kinds<T>.binary($0) }
    }
  }
}

// 7. Non-failable String.init preferred over LosslessStringConvertible.init?
func cleanString(_ s: String) -> String {
  let t = String(s.filter { $0 != "[" && $0 != "]" })
  return t
}

// 8. Parameter pack single-element pack tuple <-> pack parameter unification
struct PackEval<Cond, each Input> {
  init(cond: Cond, input: repeat each Input) {}
}
func makePackEval<Cond, each Input>(
  _ cond: Cond, _ input: repeat each Input
) -> PackEval<Cond, repeat each Input> {
  PackEval(cond: cond, input: repeat each input)
}

// 9. Mixed Substring + String operator keeping both operand bases
func groupDigits(_ s: String, _ i: String.Index) -> String {
  var out = ""
  out = "," + s[i...] + out
  return out
}

// 10. Optional.map closure returning UnsafeMutableRawPointer passed to UnsafeRawPointer?
func takeRaw(_ p: UnsafeRawPointer?) {}
func passMapped(_ opt: UnsafeMutableRawPointer?) {
  takeRaw(opt.map { $0 })
}
