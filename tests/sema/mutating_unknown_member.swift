// A variable whose member call is not known to leave it as it is (`out.append(sc)`, out of a type
// not solved) is not said never mutated; `d.decode(&it)` is the mutating `decode(_: inout I)`,
// not the static `decode(_:)`, which takes no inout
func a(_ cps: [UInt32]) -> String {
  var out = String.UnicodeScalarView()
  for c in cps { if let sc = Unicode.Scalar(c) { out.append(sc) } }
  return String(out)
}
func b() -> [UInt8] {
  var aligns: [UInt8] = []
  aligns.append(1)
  return aligns
}
func c(_ x: String) -> Int {
  var s = String.UnicodeScalarView(); s.append(contentsOf: x.unicodeScalars)
  return s.count
}
func d(_ bytes: [UInt8]) -> Int {
  var it = bytes.makeIterator()
  var dec = UTF8()
  var n = 0
  loop: while true {
    switch dec.decode(&it) {
    case .scalarValue: n += 1
    case .emptyInput: break loop
    case .error: n += 0
    }
  }
  return n
}
func m1(_ sc: Unicode.Scalar) -> Int { var out = String.UnicodeScalarView(); out.append(sc); return out.count }
func m2(_ sc: Unicode.Scalar) -> Int { var out: String.UnicodeScalarView = .init(); out.append(sc); return out.count }
func m3(_ sc: Unicode.Scalar) -> Int { var out = "".unicodeScalars; out.append(sc); return out.count }
func m4(_ c: Character) -> Int { var s = ""; s.append(c); return s.count }
func m5(_ c: Character) -> Int { var s = String(); s.append(c); return s.count }
func m6(_ b: [UInt8]) -> Int { var it = b.makeIterator(); var d = Unicode.UTF8(); _ = d.decode(&it); return 0 }
