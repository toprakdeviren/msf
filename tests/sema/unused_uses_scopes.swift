// Methods, closures, defer, function bodies: uses are counted with no false warnings
import Foundation
struct P { var x = 1; var arr = [1]
  mutating func m() { var loc = x; loc += 1; x = loc; var acc = 0; for i in arr { acc += i }; arr.append(acc) }
  func g() -> Int { var t = 0; t = x; return t }
}
final class K { var items: [Int] = []; var name = "" ; var cb: (() -> Void)?
  func run() {
    var local = 0
    items.forEach { local += $0 }
    var flag = false
    cb = { flag = true }
    _ = flag
    var tmp = items
    tmp.removeAll()
    var s = ""
    s.append("x")
    name = s
    var res: [Int] = []
    for i in 0..<3 { res.append(i) }
    items = res
    var opt: Int? = nil
    opt = 3
    _ = opt
    var d: [String: Int] = [:]
    d["a"] = 1
    items = Array(d.values)
    var pair = (1, 2)
    pair.0 += 1
    var count = 0
    defer { count += 1 }
    var line = ""
    repeat { line = "a" } while line.isEmpty
    var ii = 0
    while ii < 3 { ii += 1 }
    var xs = [1]
    xs[0] = 2
    xs += [3]
    var sw = 0
    switch sw { case 0: sw = 1; default: break }
    var u: UInt8 = 0
    withUnsafeMutableBytes(of: &u) { _ in }
    var big = [[Int]]()
    big.append([1])
    big[0].append(2)
    let cl: () -> Void = { var inner = 0; inner = 1; _ = inner }
    cl()
    var g1 = 0
    var g2 = 1
    (g1, g2) = (g2, g1)
    var e: Error? = nil
    do { try foo() } catch let err { e = err }
    _ = e
  }
}
func foo() throws {}
func h(a: inout Int) {
  a += 1
  var b = a
  b += 1
  var closureWritten = 0
  [1].forEach { closureWritten = $0 }
  var arrOfOpt: [Int?] = [nil]
  arrOfOpt[0] = 1
  var rr = 0..<3
  rr = 1..<2
  _ = rr
  var str = "s"
  str.removeFirst()
  var nn = 1
  nn = nn * 2
  var ccc = Date()
  ccc.addTimeInterval(1)
  var sdata = Data()
  sdata.append(1)
  var tt = Thread.current
  tt = Thread.main
  var fm = FileManager.default
  fm = FileManager()
  _ = fm
  var url = URL(fileURLWithPath: "/")
  url.appendPathComponent("a")
}
