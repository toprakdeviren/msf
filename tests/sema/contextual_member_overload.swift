struct Left {
    static func make(_ value: String) -> Left { Left() }
}
struct Right {
    static func make(_ value: Int) -> Right { Right() }
}
struct Wrapper {
    let chosen: Int
    init(_ value: Left) { chosen = 1 }
    init(_ value: Right) { chosen = 2 }
}
print(Wrapper(.make(42)).chosen)
