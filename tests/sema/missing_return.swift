// a function with a result whose body falls off its end: swiftc's SIL says it, and only when
// the file has no other error (missing_return.swift alone; features.swift has others: none)
func falls() -> Int {
  let y = 1                   // missing return
}

func fine() -> Int {
  let y = 1
  return y
}

struct S {
  func m() -> String {
    let s = ""                // missing return in instance method
  }
  static func t() -> Int {
    var x = 0                 // missing return in static method
  }
}

func outer() {
  func inner() -> Int {
    let z = 2                 // missing return in local function
  }
}
