// Redundant switch case patterns are reported by the Maranget pattern matrix checker.
enum Color {
    case red, green, blue
}

func dup(_ c: Color) -> Int {
    switch c {
    case .red: return 1
    case .red: return 2
    case .green, .blue: return 3
    }
}

func exhaustiveThenWild(_ c: Color) -> Int {
    switch c {
    case .red: return 1
    case .green: return 2
    case .blue: return 3
    case _: return 0
    }
}

func dupWild(_ c: Color) -> Int {
    switch c {
    case _: return 1
    case _: return 2
    }
}

func guarded(_ c: Color, _ flag: Bool) -> Int {
    switch c {
    case .red: return 1
    case .red where flag: return 2
    case .green, .blue: return 3
    }
}

func beforeDefault(_ c: Color) -> Int {
    switch c {
    case .red: return 1
    case .red: return 2
    default: return 0
    }
}
