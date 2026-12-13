// Mutation sites: member assignment, mutating member, &x, closure write, array/dictionary subscript; class member does not mutate the binding
import Foundation
struct P { var x = 1; var q = Q(); mutating func inc() { x += 1 }; func get() -> Int { x } }
struct Q { var z = 0 }
class C { var v = 0; var p = P() }
enum E { case a(Int), b }
func take(_ i: inout Int) {}
func two(_ a: inout [Int], _ b: Int) {}
func f(_ o: Int?, _ arr: inout [Int], c0: C) {
  var s1 = P()
  s1.q.z = 3
  var s2 = P()
  s2.inc()
  var s3 = P()
  _ = s3.get()
  var k1 = C()
  k1.v = 2
  var k2 = C()
  k2.p.x = 5
  var t1 = 1, t2 = 2
  (t1, t2) = (t2, t1)
  var opt: P? = P()
  opt?.x = 3
  var opt2: P? = P()
  opt2!.x = 3
  var a1 = [P()]
  a1[0].x = 1
  var d1 = [1: 2]
  d1[1] = 5
  var st = "a"
  st += "b"
  var n1 = 1
  take(&n1)
  var n2 = [1]
  two(&n2, 1)
  var n3 = [1, 2]
  n3.swapAt(0, 1)
  var n4 = [1, 2]
  n4[0] += 1
  var cnt = 0
  let cl = { cnt += 1 }
  cl()
  var captured = 0
  func inner() { captured = 1 }
  inner()
  var r1 = 0
  r1 = 1
  print(r1)
  var w1 = 0
  w1 = 1
  w1 = 2
  var pp = P()
  withUnsafeMutablePointer(to: &pp) { _ in }
  var lazy1 = 0
  defer { lazy1 = 1 }
  var e1 = E.b
  e1 = .a(1)
  switch e1 { case .a(let val): break; case .b: break }
  for var fv in [1, 2] { fv += 1 }
  for var fw in [1, 2] { print(fw) }
  if var iv = o { iv += 1 }
  if var iw = o { print(iw) }
  var s4 = "x\(1)"
  print("\(s4)")
  var kp = P()
  kp[keyPath: \P.x] = 3
  c0.v = 1
  arr.append(1)
  var unusedClosure = { 1 }
  var ok = true
  while ok { ok = false }
  var wk = 1
  wk = wk + 1
  var self1 = P()
  self1.q = Q()
  var big = P()
  let bigcopy = big
  _ = bigcopy
  var ptr = [1]
  ptr.withUnsafeMutableBufferPointer { _ in }
  var sorted = [3, 1]
  sorted.sort()
  var ssort = [3, 1]
  _ = ssort.sorted()
}
