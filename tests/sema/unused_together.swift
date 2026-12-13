// Multi-binding let/var: concise text, 'never mutated' for all; Sendable arguments and optionals, unavailable conformance
import Foundation
func f() {
  let a = 1, b = 2
  _ = a
  var c = 1, d = 2
  _ = c
  let e = 3
  var g = 4
}
nonisolated(unsafe) let s: NSString = "a"
struct E { nonisolated(unsafe) static let t: NSString = "b"; nonisolated(unsafe) static let u: [Int] = [1] }
nonisolated(unsafe) let o: Int? = 1
final class K {}
nonisolated(unsafe) let k: [K] = []
