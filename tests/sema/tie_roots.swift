// A tie is a guess (its mistakes go unreported). Each place below has one declaration swiftc
// chooses, or counts once; each `let _: String` is the mistake swiftc reports after it.
import Darwin

// The closer extension of one name (`Self: BidirectionalCollection` over the plain one).
extension MutableCollection {
  mutating func turn(subrange: Range<Index>, to start: Index) -> Int { 0 }
}
extension MutableCollection where Self: BidirectionalCollection {
  mutating func turn(subrange: Range<Index>, to start: Index) -> Int { 1 }
  mutating func turn(to start: Index) {
    let _: String = turn(subrange: startIndex..<endIndex, to: start)
  }
}

// A function value's own type is its scope's: `K` is not a new variable of the call.
func lookup<Key: Hashable>(_ table: [Key: Int], by key: (Int) -> Key, _ value: Int) {
  var copy = table
  let _: String = copy[key(value)]!
}

// A name of an associated type written as a type is its Self's: `Self.Element`.
extension Collection {
  func buffers() {
    let _: Int = [Element]()
    _ = [Element](unsafeUninitializedCapacity: 3, initializingWith: { buffer, count in
      let start = buffer.baseAddress!
      let _: String = start == start
    })
  }
}

// The overlay's and the C header's declaration of one function.
func logged(_ x: Double) {
  let _: String = Darwin.log(x)
}
