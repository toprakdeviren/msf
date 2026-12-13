// tests/scope: members after a dot and operators, looked up in the type of what is before
struct Vec { var x = 0.0, y = 0.0
  static func + (a: Vec, b: Vec) -> Vec { Vec(x: a.x + b.x, y: a.y + b.y) }
  static prefix func - (a: Vec) -> Vec { Vec(x: -a.x, y: -a.y) }
  func length() -> Double { (x * x + y * y).squareRoot() }
  var unit: Vec? { length() == 0 ? nil : self }
}
protocol Shape { var area: Double { get } }
struct Box: Shape { var side: Double; var area: Double { side * side } }
final class Scene {
  var origin = Vec()
  var shapes: [Box] = []
  func total<S: Shape>(_ s: S) -> Double { s.area + origin.length() }
  func moved(by d: Vec) -> Double { (origin + -d).unit?.x ?? origin.x + d.y }
}
let scene = Scene()
let far = scene.moved(by: Vec(x: 1, y: 2))
let box = Box(side: 2)
let sum = scene.total(box) + box.area
let name = "scene".uppercased().count
