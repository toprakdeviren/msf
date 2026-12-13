// A String where a pointer that does not change what it points to, of a C character, is (or a
// raw one): a C string (`pointer … text "String" "CChar" "Int8" "UInt8"`); of another element: no.
import Darwin
func f(_ s: String) -> Int { Int(strlen(s)) }
func g(_ p: UnsafePointer<UInt8>) {}
func h(_ r: UnsafeRawPointer) {}
func k(_ s: String) { g(s); h(s) }
func bad(_ q: UnsafePointer<Int32>, _ s: String) {}
func m(_ s: String) { bad(s, s) }
// A string literal there too (`dlsym(h, "acosf")`): a C string.
func sym(_ h: UnsafeMutableRawPointer?, _ n: UnsafePointer<CChar>) -> UnsafeMutableRawPointer? { nil }
let found = sym(nil, "acosf")
