let a = "plain \t \u{1F600} \q end"
let b = "open \(x + (y * 2)) close"
let c = "unterminated
let d = """
    first \(name)
    second "quoted" \
    joined
    """
let e = 'single'
let f = "\(g("inner \(h)"))"
let g = "interp never closes \(x
let h = 1
