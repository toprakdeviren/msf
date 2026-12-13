// a list in error at the end of the file: swiftc reports the innermost, and nothing of the
// closers around it (an element in error)
let y = (1, 2]
let z = [y, (]), 3
let x = f(g(1, [a, (b, 