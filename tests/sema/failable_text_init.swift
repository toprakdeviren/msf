// A text argument takes the failable `init?<S: StringProtocol>(_: S)`, not one whose
// generic parameter's constraint (`T: BinaryInteger`) the argument does not meet; a type
// alias of another name (`UnicodeScalar` = `Unicode.Scalar`) is that type.
func f(_ s: String) -> Int {
  guard let n = Int(s.dropFirst()) else { return 0 }
  return n
}
func g(_ s: Substring) -> UInt32 { return UInt32(s)! }
func h(_ b: UInt8) -> Character { Character(UnicodeScalar(b)) }
func k(_ u: UnicodeScalar) -> Unicode.Scalar { let x: Unicode.Scalar = u; return x }
func m(_ v: [String]) -> (Int, Int) { (Int(v[0])!, Int(v[1])!) }

func bad(_ n: Int) -> Int { guard let x = Int(n) else { return 0 }; return x }
