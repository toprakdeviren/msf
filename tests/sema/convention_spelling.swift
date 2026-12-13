let f: @convention(c) (Int) -> Int = { $0 }
let g: @convention(block) (Int) -> Int = { $0 }
let h: (@convention(c) (Int) -> Int)? = nil
func use(_ p: @convention(c) (Int) -> Int) {}
let n: Int = f
