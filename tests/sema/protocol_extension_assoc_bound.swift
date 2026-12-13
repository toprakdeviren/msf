protocol P {
    associatedtype Scalar: Equatable
}

extension P where Scalar == Int {
    func f(_ x: Scalar) -> Int { x }
}
