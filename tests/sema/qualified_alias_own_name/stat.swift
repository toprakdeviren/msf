// A qualified type of another file's alias whose last name is a type of this file
// (`CInterop.DeviceID` in the file of `struct DeviceID`): the summary, read before the universe,
// keeps it as written (CInterop is no module's name), not this struct; its own
// `init(rawValue:)` takes an Int32, not RawRepresentable's `init?(rawValue:)`.
public struct DeviceID: RawRepresentable {
  public var rawValue: CInterop.DeviceID
  public init(rawValue: CInterop.DeviceID) { self.rawValue = rawValue }
}
public struct St { public var st_dev: Int32 = 0 }
public struct Stat {
  public var raw = St()
  public var deviceID: DeviceID { return DeviceID(rawValue: raw.st_dev) }
}
