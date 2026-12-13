// A type's name called (`U(path:)`): the initializer it chooses is used, with its availability
struct U {
    @available(*, unavailable) init(path: String) {}
    @available(*, deprecated) init(file: String) {}
    @available(*, deprecated, message: "use init()") init(old: Int) {}
    init() {}
    @available(*, deprecated) func wraps() -> U { U(file: "x") }
}
func use() {
    _ = U(path: "a")
    _ = U(file: "a")
    _ = U(old: 1)
    _ = U.init(file: "a")
    _ = U()
}
