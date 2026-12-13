// Foundation declares a nested PredicateExpressions.Range; the loop variable of `0..<n` stays Int.
import Foundation
final class Box {
  var _a: [NSObject] = []
  func same(_ a: NSObject, _ b: NSObject) -> Bool { a === b }
  func idx(_ o: NSObject) -> Int? {
    for i in 0..<_a.count where same(_a[i], o) { return i }
    return nil
  }
}
struct B { var blanks: [Int: String] = [:] }
func node(_ s: String) -> String { s }
func xml(_ kids: [String], _ b: B, _ blanks: Bool) -> String {
  var s = ""
  for i in 0...kids.count {
    if blanks, let w = b.blanks[i] { s += w }
    if i < kids.count { s += node(kids[i]) }
  }
  return s
}
