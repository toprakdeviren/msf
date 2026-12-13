// An attribute in a stored property's type (`@MainActor () -> Void` in a tuple) is no property
// wrapper: the class still has its implicit `init()` (`G()` a G, not a `G?` its use made it).
final class G {
  var actions: [(target: Int, run: @MainActor () -> Void)] = []
}
var keep: G? = nil
var all: [G] = []
func add() {
  let c = G()
  keep = c
  all.append(c)
}
