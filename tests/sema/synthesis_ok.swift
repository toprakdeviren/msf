// Valid synthesis: conforming member types (payloadless enum, raw type, Foundation, extension), implied protocols declared
import Foundation
struct Plain {}
extension Plain: Equatable {}
enum Color { case red, green }
enum Raw: Int { case a = 1 }
enum Color2: String, Codable { case a }
struct P1: Equatable, Hashable { var c: Color; var r: Raw; var s: String; var d: Date; var u: UUID; var a: [Int]; var o: Int? }
struct P2: Codable { var c: Color2; var s: String; var d: Date; var url: URL }
struct P3: Comparable { var x: Int; static func < (l: P3, r: P3) -> Bool { l.x < r.x } }
enum P4: Comparable { case a, b }
struct Box<T> { var v: T }
extension Box: Equatable where T: Equatable {}
struct Gen<T: Hashable>: Hashable { var v: T }
enum Payload: Hashable { case n(Int), c(Color), s(P1), t(Color2), p(Plain2) }
struct Plain2: Hashable {}
struct W: Hashable { var p: P1; var e: Payload; var f: Nested; struct Nested: Hashable { var x: Int } }
struct Static: Equatable { var c: Color; static var cache: (() -> Void)? = nil; var computed: Int { 1 } }
class K: Hashable { var x = 1; static func == (a: K, b: K) -> Bool { a.x == b.x }; func hash(into h: inout Hasher) { h.combine(x) } }
class K2: Codable { var c: Color2 = .a; var s: String = "" }
struct Coded: Codable { var a: Int; init(from decoder: Decoder) throws { a = 1 }; func encode(to e: Encoder) throws {} }
struct Decoded: Decodable { var a: Int; var c: Color2 }
struct Wrapped: Hashable, Codable { var a: [[String]]; var o: [Int?]?; var d: [String: [Color2]?]; var s: Set<String>; var r: Color2? }
struct Wrapped2: Codable { var a: [Wrapped]; var d: [String: Wrapped?]; var o: Wrapped? }
struct Wrapped3<T: Hashable>: Hashable { var a: [T]; var o: T? }
enum Wrapped4: Hashable, Codable { case a([Color2]), b(Color2?) }
struct Phantom<T> {}
extension Phantom: Equatable {}
struct UsesPhantom: Equatable { var p: Phantom<Plain> }
