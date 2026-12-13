struct Pt { var x = 0; var y = 0; var sum: Int { get { x + y } set { x = newValue } } }
struct Box { var pts = [Pt()]; var t = (1, 2) }
func bump(_ v: inout Int) { v += 1 }
var b = Box()
b.pts[0].x = 5
b.pts[0].sum += 1
b.t.0 = 3
bump(&b.pts[0].y)
b.pts.append(Pt())
var o: Box? = Box()
o?.pts[0].x = 1
struct Q { var n = 0; mutating func inc() { n += 1 } }
