// The outer type, in a file of its own: its nested type's extensions (b.swift) see its parameter
class Unit {}
class Dimension: Unit {}
final class UnitTemperature: Dimension {}
struct Usage<UnitType: Dimension> {}
struct Meas<UnitType: Unit> {}
