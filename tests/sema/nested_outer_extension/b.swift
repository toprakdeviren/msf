// `Meas<UnitTemperature>.Style(…)`: the nested type with its outer's argument; `self` in an
// extension of the nested type: of its outer's parameter (`where UnitType == …` of it)
extension Meas where UnitType: Dimension {
    struct Style {
        struct Width { static var wide: Width { Width() } }
        var usage: Usage<UnitType>?
        init(width: Width, usage: Usage<UnitType>? = nil, n: Int? = nil) { self.usage = usage }
        func s(_ u: Usage<UnitType>) {}
    }
}
extension Meas.Style where UnitType == UnitTemperature {
    init(width: Width, usage: Usage<UnitTemperature>? = nil, hides: Bool) { self.init(width: width, usage: usage, n: nil) }
    func g(_ u: Usage<UnitTemperature>) { s(u); self.s(u) }
}
extension Meas.Style {
    func h(_ u: Usage<UnitType>) { s(u); self.s(u) }
}
func make(width: Meas<UnitTemperature>.Style.Width = .wide, usage: Usage<UnitTemperature>? = nil) -> Meas<UnitTemperature>.Style {
    Meas<UnitTemperature>.Style(width: width, usage: usage, n: nil)
}
