typealias X = Int
protocol P { var v: Int { get }
 static var s: Q { get } }
enum Q: P { case s
 var v: X { 1 } }
struct A: P { let v: Swift.Int; static let s = Q.s }
struct B: P { var v = 1; static var s: Q { .s } }
struct C { struct Int {} }
extension C: P { var v: Swift.Int { 1 }; static var s: Q { .s } }
protocol R { var w: Double { get } }
struct D: R { var w: Double = 1 }
import Foundation
struct E: R { var w: CGFloat = 1 }
protocol P9 { var v: Int { get } }
struct T9: P9 { var v: String { "" } }
