class Counter {
  var count = 0
  func make() -> () -> Int {
    let step = 2
    var total = 0
    return { [weak self] in
      total += step
      return (self?.count ?? 0) + total
    }
  }
  func bump() -> () -> Void { { self.count += 1 } }
  func implicit() -> () -> Int { { [unowned self] in count } }
}
func outer() -> Int {
  var x = 1
  func inner() -> Int { x += 1; return x }
  let f = { inner() + x }
  return f()
}
