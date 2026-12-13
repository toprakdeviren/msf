// Exhaustiveness, a function's end, availability, inout arguments.
enum E { case a, b(Int), c }

func full(e: E) -> Int {
  switch e {
  case .a: return 1
  case .b(let v): return v
  case .c: return 3
  }
}

func partial(e: E) -> Int {
  switch e {                  // switch must be exhaustive
  case .a: return 1
  case .b(_): return 2
  }
}

func defaulted(e: E) -> Int {
  switch e {
  case .a: return 1
  default: return 0
  }
}

func valued(e: E) -> Int {
  switch e {
  case .a, .c: return 1
  case .b(1): return 2
  case .b: return 3
  }
}

func falls() -> Int {
  let y = 1                   // missing return
}

func fine() -> Int {
  let y = 1
  return y
}

func nothing() {
  let y = 1
  _ = y
}

struct S {
  func m() -> String {
    let s = ""                // missing return in instance method
  }
  static func t() -> Int {
    var x = 0                 // missing return in static method
  }
}

@available(*, unavailable)
func old() {}

@available(*, unavailable)
func alsoOld() { old() }

func useOld() {
  old()                       // unavailable
}

func bump(_ x: inout Int) { x += 1 }

func pass() {
  let a = 1
  var b = 2
  bump(&a)                    // immutable inout
  bump(&b)
}

func outer() {
  func inner() -> Int {
    let z = 2                 // missing return in local function
  }
}
