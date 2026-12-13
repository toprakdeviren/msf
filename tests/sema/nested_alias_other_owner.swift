// A `typealias PublicKey = …` among one type's members is not the name of another type's:
// `publicKeyShare.impl` is P256.KeyAgreement.PublicKey's (`NIST<P256>`), not that of the
// MLKEM768.PublicKey the other type's alias names.
struct NIST<C> { var keyBytes: [UInt8] }
struct Other<C> { var cc: Int }
enum MLKEM768 {}
extension MLKEM768 {
  struct PublicKey { var impl: Other<MLKEM768> }
  struct PrivateKey {
    typealias PublicKey = MLKEM768.PublicKey
  }
}
enum P256 {}
extension P256 {
  enum KeyAgreement {
    struct PublicKey { var impl: NIST<P256> }
    struct PrivateKey {
      func ecdh(with publicKeyShare: PublicKey) -> Int { return publicKeyShare.impl.keyBytes.count }
      typealias PublicKey = P256.KeyAgreement.PublicKey
    }
  }
}
