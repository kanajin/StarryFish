import CryptoKit
import Foundation

// Both archive formats use CryptoKit. The legacy backup authenticates its
// full header. SFPACK01 authenticates only the version and salt.
@_cdecl("StarryFishBackupGCM")
public func backupGCM(_ encrypt: Int32, _ keyBytes: UnsafePointer<UInt8>?, _ header: UnsafePointer<UInt8>?,
                      _ input: UnsafePointer<UInt8>?, _ length: Int32, _ output: UnsafeMutablePointer<UInt8>?,
                      _ tag: UnsafeMutablePointer<UInt8>?, _ profile: Int32) -> Int32 {
    guard profile == 0 || profile == 1 else { return 1 }
    guard encrypt == 0 || encrypt == 1, let keyBytes, let header, let input, let output, let tag,
          length > 0, length <= (profile == 1 ? 64 : 16) * 1024 * 1024 else { return 1 }
    do {
        let key = SymmetricKey(data: UnsafeRawBufferPointer(start: keyBytes, count: 32))
        let nonce = try AES.GCM.Nonce(data: UnsafeRawBufferPointer(start: header.advanced(by: profile == 1 ? 24 : 40), count: 12))
        let aad = UnsafeRawBufferPointer(start: header, count: profile == 1 ? 24 : 52)
        let bytes = UnsafeRawBufferPointer(start: input, count: Int(length))
        if encrypt == 1 {
            let sealed = try AES.GCM.seal(bytes, using: key, nonce: nonce, authenticating: aad)
            guard sealed.ciphertext.count == Int(length), sealed.tag.count == 16 else { return 1 }
            sealed.ciphertext.copyBytes(to: output, count: Int(length))
            sealed.tag.copyBytes(to: tag, count: 16)
        } else {
            let box = try AES.GCM.SealedBox(nonce: nonce, ciphertext: bytes,
                                          tag: UnsafeRawBufferPointer(start: tag, count: 16))
            var plaintext = try AES.GCM.open(box, using: key, authenticating: aad)
            defer { plaintext.resetBytes(in: plaintext.startIndex..<plaintext.endIndex) }
            guard plaintext.count == Int(length) else { return 1 }
            plaintext.copyBytes(to: output, count: Int(length))
        }
        return 0
    } catch { return 1 }
}
