// A class's own nested type hides what its superclass (not known here) might have of the name:
// `Group()` is the nested type's initializer, not a name that may be the superclass's too.
open class Undo: UnknownBase {
  private final class Group {
    var name = ""
  }
  private var collecting: Group?
  private var stack: [Group] = []
  private func run(_ g: Group) {
    let c = Group(); c.name = g.name
    collecting = c
    stack.append(c)
  }
}
