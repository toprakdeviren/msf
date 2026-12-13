let a = [1, 2]
for x in a.nosuch { _ = x }
let b = ["k": 1.5]
let c = b.nosuch
let r = #/
a
/#[0]
let ok = a.count + a.map { $0 }.count
