func coalescingClosureLiteral(_ value: Float?) -> Float {
    value ?? { return 0 }()
}

func coalescingClosureWithStatements(_ input: [Int: Float], key: Int) -> Float {
    var values = input
    return values[key] ?? {
        values[key] = 0
        return 0
    }()
}
