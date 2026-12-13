protocol ValueRepresentation {
    var raw: Int { get }
}

struct Box: ExpressibleByDictionaryLiteral {
    typealias Key = String
    typealias Value = (any ValueRepresentation)?
    init(dictionaryLiteral elements: (String, (any ValueRepresentation)?)...) {}

    subscript<Value: ValueRepresentation>(key: String, as type: Value.Type = Value.self) -> Value? {
        get { nil }
        set { _ = newValue?.raw }
    }
}
