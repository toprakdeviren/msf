enum Res<S, F> { case ok(S) }
extension Res {
    struct Pub {
        typealias Output = S
        let result: Res<Res<S, F>.Pub.Output, F>
        func q() -> Res<S, F> { result }
    }
}

struct H<T> {
    var t: T
    func a(_ s: T) -> H<String> { H(t: s) }
    func d() -> H<String> { return self }
    func mk(_ s: String) -> H<String> { H(t: s) }
}
