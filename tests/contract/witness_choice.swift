protocol P {
  func f(_ x: Int) -> Int
  func f(_ x: String) -> Int
  var n: Int { get }
}
struct S: P {
  func f(_ x: Int) -> Int { 1 }
  func f(_ x: String) -> Int { 2 }
  func f<T>(_ x: T) -> Int { 3 }
  var n: Int { 0 }
  func n(where: Int) -> Int { 0 }
}
struct O: OptionSet { let rawValue: Int }
struct C: Collection {
  var startIndex: Int { 0 }
  var endIndex: Int { 1 }
  subscript(i: Int) -> Int { i }
  func index(after i: Int) -> Int { i + 1 }
}
