// A literal case label of a switch over a pattern's value (`op` of `.expr(let op, …)`, the
// pattern of a loop's element): its default (String) waits for what the pattern gives the value
// (Character?), not before it.
struct Template {
  enum Part { case literal(String); case expr(op: Character?, vars: [Int]) }
  var parts: [Part] = []
  func expand() -> Int {
    for p in parts {
      switch p {
      case .literal: return 0
      case .expr(let op, let vars):
        switch op {
        case "+": return 1
        default: return vars.count
        }
      }
    }
    return 0
  }
}
