var blk: ((Int) -> Any?)? = nil
let r = blk!(1)
let g: (Int) -> String = { _ in "" }
let s = g(1)
func box(_ x: Any) {}
box(r)
