// What a type's declaration may hold, and where (spec/swift/sema `stored`, `uninitialized`,
// `recursive`, `stored_in_extension`, `nested`, `captures`).
import Foundation

class NoInit {               // has no initializers
  var a: Int
  let b: String
  var c: Int?
  lazy var d = 1
  static var e: Int = 1
}

class WithInit {
  var a: Int
  init() { a = 1 }
}

class OnlyConvenience {      // has no initializers
  var a: Int
  convenience init(x: Int) { self.init() }
}

class Decoded: Decodable {
  var a: Int
}

actor Counter {              // has no initializers
  var n: Int
}

class Wrapped {
  @Published var a: Int
}

struct Fine { var a: Int }

struct Loop {                // recursively contains it
  var next: Loop
}

struct A1 { var b: B1 }      // recursively contains it
struct B1 { var a: A1 }      // recursively contains it
struct Outer { var a: A1 }   // infinite size
struct Opt { var next: Opt? }
struct Gen<T> { var g: Gen<T> }
indirect enum Tree { case leaf, node(Tree) }

protocol P {}
extension P {
  static var shared = 1      // not supported in protocol extensions
  static var computed: Int { 1 }
}
extension Fine {
  static var other = 1
}

func generic<T>(_ t: T) {
  struct Local {}            // cannot be nested in generic function
  let c = { () -> Void in
    struct InClosure {}      // in closure in generic context
  }
  _ = c
}

func plain() {
  struct Local {}
  let c = {
    struct InClosure {}
  }
  _ = c
}

struct Box<T> {
  func method() {
    class Inner {}           // cannot be nested in generic function
  }
}

func outer() {
  let x = 1
  var y = 2
  func helper() -> Int { x }
  struct S {
    func f() -> Int { x + y }   // cannot close over x, y
    func g() -> Int { helper() }
  }
  y = 3
}

func params(p: Int) {
  class C {
    func f() -> Int { p }       // cannot close over p
  }
}
