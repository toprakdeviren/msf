// A module's candidate's own type parameters (`init<C, Encoding>(decoding: C, as: Encoding.Type)`
// of String): new variables of their names, before any type of them (Foundation's
// `String.Encoding`); String(decoding:as:) a String.
import Foundation
func valid(_ s: String) -> Bool { !s.isEmpty }
func text(_ bytes: ArraySlice<UInt8>) -> String? {
  let str = String(decoding: bytes, as: UTF8.self)
  if valid(str) { return str }
  return nil
}
func word(_ p: UnsafeRawPointer) -> UInt32 { let w = p.load(as: UInt32.self); return w >> 2 }
