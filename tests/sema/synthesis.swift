// Synthesis diagnostics: member conformance, raw type (literal, Equatable, associated values), implied Codable/Hashable
struct NE {}
enum E1: NE { case a }
enum E4: Int { case a(Int) }
struct S1: Equatable { var x: NE }
struct S2: Hashable { var f: () -> Void }
enum E5: Equatable { case a(NE) }
struct S3: Codable { var x: NE }
enum E6: Int, Equatable { case a; case b }
class C1: Equatable { var x = 1 }
enum E7: Comparable { case a(NE) }
struct G1<T>: Equatable { var n: NE }
struct C2: Equatable { var a: [NE] }
struct C3: Equatable { var o: NE? }
struct C4: Hashable { var d: [String: NE] }
struct C5: Equatable { var t: (NE, Int) }
struct C6: Codable { var a: [[NE?]] }
struct C7: Equatable { var a, b: NE }
enum E8: Hashable { case a(NE) }
