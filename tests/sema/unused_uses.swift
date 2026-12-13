// Declaration uses: unused, write-only, read-only; writes (assignment, inout operator, mutating member, &x, value-type member) do not count as reads
struct P1 { var x = 1; mutating func inc() { x += 1 } }
class C1 { var v = 0 }
func usesA(_ o: Int?) {
  let a = 1
  var b = 2
  b = 3
  var c = 0
  c += 1
  var d = [1]
  d.append(2)
  var e = P1()
  e.inc()
  var g = P1()
  g.x = 4
  let k = C1()
  k.v = 5
  var h = 1
  withUnsafeMutablePointer(to: &h) { _ in }
  if let z = o { }
  guard let y = o else { return }
  for i in 0..<3 { }
  let (p, q) = (1, 2)
  _ = p
  var m = 1
  _ = m
  var n: Int
  n = 1
  _ = n
  var cl = 0
  let fn = { cl += 1 }
  fn()
  var u = 1
  func inner() { _ = u }
  inner()
  var arr = [1,2]
  arr[0] = 3
  var w = 1
  w = w + 1
}
func usesB(x: Int) {
  var x = x
  x += 1
  let r = x
}

enum E7 { case a(Int, Int), b(String) }
func foo7() throws -> Int { 1 }
func usesC(_ o: Int?, _ e: E7, _ arr: [Int]) {
  if var v = o { _ = v }
  guard var g = o else { return }
  _ = g
  while let w = o { break }
  if case .a(let p, let q) = e { _ = p }
  switch e { case .a(let x, var y): _ = x; case .b(let s): break }
  for (i, j) in arr.enumerated() { _ = i }
  for var m in arr { _ = m }
  do { _ = try foo7() } catch let err { }
  let (aa, bb) = (1, 2)
  var (cc, dd) = (1, 2)
  _ = cc
  let closure = { (a: Int, b: Int) in a }
  _ = closure
  let unusedFn = { 1 }
  func localF() {}
  if let a = o, let b = o { _ = a }
  var counter = 0
  counter = counter + 1
  var lbl = 0
  lbl = 1
  _ = lbl
  var x1: Int
  x1 = 1
  var x2: Int
  x2 = 1
  _ = x2
  var arr2 = [1]
  arr2 = [2]
  let nested = [[1]]
  for row in nested { for cell in row { } }
}
