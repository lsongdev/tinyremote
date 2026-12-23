import Foundation
#if TAILREMOTE_EMBED_WEB
import Compression
#endif

/// Standalone distribution assets; development builds can explicitly use a directory.
enum EmbeddedWebAssets {
    static var available: Bool {
        #if TAILREMOTE_EMBED_WEB
        true
        #else
        false
        #endif
    }

    static func read(_ name: String) -> Data? {
        #if TAILREMOTE_EMBED_WEB
        guard let (size, encoded) = EmbeddedWebData.entry(name), size >= 0,
              let compressed = Data(base64Encoded: encoded) else { return nil }
        if size == 0 { return Data() }
        var data = Data(count: size)
        let decoded = data.withUnsafeMutableBytes { output in
            compressed.withUnsafeBytes { input in
                compression_decode_buffer(output.bindMemory(to: UInt8.self).baseAddress!, size,
                    input.bindMemory(to: UInt8.self).baseAddress!, compressed.count, nil, COMPRESSION_ZLIB)
            }
        }
        return decoded == size ? data : nil
        #else
        return nil
        #endif
    }
}
