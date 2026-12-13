protocol MarkerP {}

// 1. 16+ scalar single-grapheme Character literal (base + 18 combining acute accents, UAX #29 GB9)
let longGrapheme: Character = "e\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}"
let twoLongGraphemes: Character = "ae\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}\u{0301}"

// 2. Structural `equated_at`: `U == Int, T: MarkerP` or another `T == Int` elsewhere must not silence `T -> Int`
func otherEquated<T>(_ x: T) -> Int where T == Int {
  return x
}

func unequatedWithSibling<T, U>(_ x: T, _ y: U) -> Int where U == Int, T: MarkerP {
  _ = y
  return x
}

// 3. `P?.none` optional representation
let pNone: (any MarkerP)? = MarkerP?.none

// 4. Availability guard inside a selected `#if` / `#else` arm propagates past `#endif`
@available(macOS 99.0, *)
func futureAPI() -> Int { 1 }

func guardedByTrueIf() -> Int {
#if true
  guard #available(macOS 99.0, *) else { return 0 }
#else
  return -1
#endif
  return futureAPI()
}

func guardedByElseArm() -> Int {
#if false
  return -1
#else
  guard #available(macOS 99.0, *) else { return 0 }
#endif
  return futureAPI()
}

func unguardedAfterIf() -> Int {
#if false
  guard #available(macOS 99.0, *) else { return 0 }
#endif
  return futureAPI()
}
