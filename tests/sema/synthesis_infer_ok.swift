// Accepted by swiftc: inferred members and matching generic parameters produce no diagnostics
struct P: Hashable { var x = 0 }
struct A: Hashable { var a = 1; var b = "s"; var c = [1, 2]; var d = [String: Int](); var e = P(); var f = Set<Int>(); var h = 1.5 }
struct B1<T: Equatable>: Equatable { var a: [T] }
struct B2<T>: Equatable where T: Equatable { var a: T }
struct B3<T: Hashable>: Hashable { var a: [T: Int] }
struct B4<T> { var a: [T] }
extension B4: Equatable where T: Equatable {}
struct B5<T: Comparable>: Equatable { var a: T }
struct B6<T: Codable>: Codable { var a: T }
struct B7<T: Hashable>: Equatable { var a: T }
enum B8<T: Equatable>: Equatable { case a(T), b }
class B9<T>: Equatable { var a: T; init(a: T) { self.a = a }; static func == (l: B9, r: B9) -> Bool { true } }
