// Calls' effects (spec/swift/sema `effects`): every branch, swiftc's diagnostics.
struct E: Error {}

func f() throws -> Int { 1 }
func r(_ g: () throws -> Int) rethrows -> Int { try g() }
func typed() throws(E) -> Int { 1 }
func af() async -> Int { 1 }
func atf() async throws -> Int { 1 }
func g(_ x: Int) -> Int { x }

func throwing() throws {
  _ = f()                 // not marked with 'try'
  _ = try f()
  func inner() {
    _ = f()               // not marked, not handled
  }
  let c = { f() }         // a closure's effects are inferred
  _ = c
}

func plain() {
  _ = f()                 // not marked, not handled
  _ = try f()             // not handled, at the try
  _ = try? f()
  _ = try! f()
  do {
    _ = try f()
    _ = f()               // not marked with 'try'
  } catch {}
  do {
    _ = try f()           // a do with no catch: not handled
  }
  _ = g(try f())          // an argument: an autoclosure may throw
  _ = r { 1 }
  _ = typed()             // typed throws: may be Never
  _ = af()                // async in a function that is not
}

func asyncs() async throws {
  _ = af()                // not marked with 'await'
  _ = await af()
  _ = try atf()           // not marked with 'await', at the try
  _ = try await atf()
  async let x = af()
  _ = await x
}

struct S {
  init() throws { _ = f() }      // not marked with 'try'
  var p: Int {
    get throws { f() }           // not marked with 'try'
  }
  func m() throws -> Int { 1 }
  func n() { _ = m() }           // not marked, not handled
  let v = try? f()
}

_ = try f()               // the top: a script may throw
