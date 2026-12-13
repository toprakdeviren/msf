precedencegroup PipeRight {
    associativity: left
    higherThan: DefaultPrecedence
}
precedencegroup Power {
    associativity: right
    higherThan: MultiplicationPrecedence
}
infix operator |> : PipeRight
infix operator ** : Power
infix operator <> 
let a = x |> f |> g
let b = 2 ** 3 ** 4 * 5
let c = p <> q == r
let d = try f() + g()
