// Synthesis checks: inferred member types, generic parameterized members, protocol extensions
struct NE {}
struct E1: Equatable {}
struct S1: Equatable { var a = NE() }
struct S2: Equatable { var a: Int, b = NE() }
struct S3: Equatable { var a = [NE()] }
struct S4: Equatable { var t = (1, 2) }
struct S5: Hashable { var f = { 1 } }
struct S6: Codable { var b = NE() }
struct B1<T>: Equatable { var a: [T] }
struct B2<T>: Equatable { var a: T? }
struct B3<T, U: Equatable>: Equatable { var a: U; var b: T }
struct B4<T>: Hashable { var a: T }
struct B5<T>: Codable { var a: T }
struct B6<T: Equatable>: Hashable { var a: T }
enum B7<T>: Equatable { case a(T) }
struct X1: Hashable { var a: E1 }
struct Y1: Equatable { var a: [Error] }
