// `try? x`: an optional of x's type, x's own when it is one already (`through Try optional '?'
// flat`); `try! x` and `try x`: x's.
import Foundation
func f(_ u: URL) { guard let d = try? Data(contentsOf: u) else { return }; _ = d }
func g() throws -> Int { 1 }
func h() -> Int? { let x = try? g(); return x }
func k() -> Int { let y = try! g(); return y }
func m() throws -> Int? { nil }
func n() -> Int? { let z = try? m(); return z }
func bad() -> String { let w = try? g(); let s: String = w; return s }
