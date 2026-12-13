// `self` of a class's method that gives `Self` is that `Self` (a subclass's), not the class
class Node {
  var name = "n"
  var parent: Node?
  func rename(_ name: String) -> Self { self.name = name; return self }
  func link(_ child: Node) -> Self { child.parent = self; return self }
  func optional() -> Self? { self }
  func asClass() -> Self { let node: Node = self; _ = node; return self }
  func wrong() -> Self { let _: Int = self; return self }
  func wrongOptional() -> Self? { let _: Int = self; return self }
  func wrongBound() -> Self { let me = self; let _: String = me; return self }
  func member() -> Self { let _: String = self.name; let _: Int = name; return self }
}
final class Leaf { func wrong() -> Self { let _: Int = self; return self } }
struct Plain { func wrong() -> Self { let _: Int = self; return self } }
