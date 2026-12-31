import CTailRTC
import Foundation

enum BinaryControlFrame: Equatable {
    struct ClipboardFileRecord: Equatable {
        let size: UInt64
        let token: String
        let name: String
    }

    case cursorEmbedded(Bool)
    case cursorShape(String)
    case clipboardText(fetch: Bool, text: String)
    case clipboardFile([ClipboardFileRecord])
    case sasResult(Bool)
    case clipboardRich
    case hostUpdate(stateCode: UInt8, progressPct: UInt8, available: String, error: String, notes: String)

    static let maxClipboardFileRecords = Int(TR_WIRE_MAX_CLIPBOARD_FILES)

    private static func encodeControl(_ ctrl: inout tr_wire_control_t, capacity: Int) -> Data? {
        var data = Data(count: max(1, capacity))
        var written = 0
        let ok = data.withUnsafeMutableBytes { raw -> Bool in
            guard let dst = raw.baseAddress?.assumingMemoryBound(to: UInt8.self) else { return false }
            return tr_wire_encode_control(&ctrl, dst, capacity, &written)
        }
        guard ok else { return nil }
        data.removeSubrange(written..<data.count)
        return data
    }

    static func encodeCursorEmbedded(_ embedded: Bool) -> Data {
        var out: (UInt8, UInt8) = (0, 0)
        return withUnsafeMutableBytes(of: &out) { raw in
            guard let dst = raw.bindMemory(to: UInt8.self).baseAddress else { return Data() }
            let len = tr_wire_encode_cursor_embedded(embedded, dst)
            return Data(bytes: dst, count: len)
        }
    }

    static func encodeCursorShape(_ shape: String) -> Data {
        let bytes = Array(shape.utf8.prefix(Int(UInt8.max)))
        var data = Data(count: 2 + bytes.count)
        let written = bytes.withUnsafeBufferPointer { src in
            data.withUnsafeMutableBytes { dst -> Int in
                guard let dstPtr = dst.baseAddress?.assumingMemoryBound(to: UInt8.self) else { return 0 }
                return tr_wire_encode_cursor_shape(src.baseAddress, bytes.count, dstPtr, 2 + bytes.count)
            }
        }
        data.removeSubrange(written..<data.count)
        return data
    }

    static func encodeClipboardText(_ text: String) -> Data {
        let bytes = Array(text.utf8)
        return bytes.withUnsafeBufferPointer { src in
            var ctrl = tr_wire_control_t()
            ctrl.op = UInt8(TR_WIRE_OP_CLIPBOARD_TEXT)
            ctrl.u.clipboard_text.fetch = false
            ctrl.u.clipboard_text.len = UInt32(bytes.count)
            ctrl.u.clipboard_text.utf8 = src.baseAddress
            return encodeControl(&ctrl, capacity: 6 + bytes.count) ?? Data()
        }
    }

    static func encodeClipboardTextFetch() -> Data {
        var ctrl = tr_wire_control_t()
        ctrl.op = UInt8(TR_WIRE_OP_CLIPBOARD_TEXT)
        ctrl.u.clipboard_text.fetch = true
        return encodeControl(&ctrl, capacity: 6) ?? Data()
    }

    static func encodeClipboardFiles(_ files: [ClipboardFileRecord]) -> Data? {
        var tokenBlob: [UInt8] = []
        var nameBlob: [UInt8] = []
        var entries: [(size: UInt64, tokOff: Int, tokLen: UInt16, nameOff: Int, nameLen: UInt16)] = []
        entries.reserveCapacity(min(files.count, maxClipboardFileRecords))
        var totalBytes = 3
        for file in files {
            if entries.count >= maxClipboardFileRecords { break }
            let tokenBytes = Array(file.token.utf8)
            let nameBytes = Array(file.name.utf8)
            guard tokenBytes.count <= Int(UInt16.max), nameBytes.count <= Int(UInt16.max) else { continue }
            let tokOff = tokenBlob.count
            tokenBlob.append(contentsOf: tokenBytes)
            let nameOff = nameBlob.count
            nameBlob.append(contentsOf: nameBytes)
            entries.append((file.size, tokOff, UInt16(tokenBytes.count), nameOff, UInt16(nameBytes.count)))
            totalBytes += 12 + tokenBytes.count + nameBytes.count
        }
        guard !entries.isEmpty else { return nil }
        return tokenBlob.withUnsafeBufferPointer { tokBuf in
            nameBlob.withUnsafeBufferPointer { nameBuf in
                var ctrl = tr_wire_control_t()
                ctrl.op = UInt8(TR_WIRE_OP_CLIPBOARD_FILE)
                ctrl.u.clipboard_file.count = UInt16(entries.count)
                withUnsafeMutablePointer(to: &ctrl.u.clipboard_file.files) { tuplePtr in
                    let recs = UnsafeMutableRawPointer(tuplePtr).assumingMemoryBound(to: tr_wire_clip_file_t.self)
                    for (idx, item) in entries.enumerated() {
                        recs[idx].size = item.size
                        recs[idx].token_len = item.tokLen
                        recs[idx].token = item.tokLen > 0 ? tokBuf.baseAddress?.advanced(by: item.tokOff) : nil
                        recs[idx].name_len = item.nameLen
                        recs[idx].name = item.nameLen > 0 ? nameBuf.baseAddress?.advanced(by: item.nameOff) : nil
                    }
                }
                return encodeControl(&ctrl, capacity: totalBytes)
            }
        }
    }

    static func encodeSASResult(_ ok: Bool) -> Data {
        var out: (UInt8, UInt8) = (0, 0)
        return withUnsafeMutableBytes(of: &out) { raw in
            guard let dst = raw.bindMemory(to: UInt8.self).baseAddress else { return Data() }
            let len = tr_wire_encode_sas_result(ok, dst)
            return Data(bytes: dst, count: len)
        }
    }

    static func encodeClipboardRich() -> Data {
        var out: (UInt8, UInt8) = (0, 0)
        return withUnsafeMutableBytes(of: &out) { raw in
            guard let dst = raw.bindMemory(to: UInt8.self).baseAddress else { return Data() }
            let len = tr_wire_encode_clipboard_rich(false, dst)
            return Data(bytes: dst, count: len)
        }
    }

    static func hostUpdateStateCode(for state: String) -> UInt8? {
        switch state {
        case "idle": return 0
        case "checking": return 1
        case "available": return 2
        case "downloading": return 3
        case "verifying": return 4
        case "installing": return 5
        case "error": return 6
        default: return nil
        }
    }

    static func encodeHostUpdate(
        stateCode: UInt8,
        progressPct: UInt8 = 255,
        available: String,
        error: String,
        notes: String = ""
    ) -> Data? {
        let availBytes = Array(available.utf8)
        let errBytes = Array(error.utf8)
        let notesBytes = Array(notes.utf8)
        guard availBytes.count <= Int(UInt16.max),
              errBytes.count <= Int(UInt16.max),
              notesBytes.count <= Int(UInt16.max) else { return nil }
        let cap = 9 + availBytes.count + errBytes.count + notesBytes.count
        return availBytes.withUnsafeBufferPointer { availBuf in
            errBytes.withUnsafeBufferPointer { errBuf in
                notesBytes.withUnsafeBufferPointer { notesBuf in
                    var ctrl = tr_wire_control_t()
                    ctrl.op = UInt8(TR_WIRE_OP_HOST_UPDATE)
                    ctrl.u.host_update.state_code = stateCode
                    ctrl.u.host_update.progress_pct = progressPct
                    ctrl.u.host_update.avail_len = UInt16(availBytes.count)
                    ctrl.u.host_update.avail = availBuf.baseAddress
                    ctrl.u.host_update.err_len = UInt16(errBytes.count)
                    ctrl.u.host_update.err = errBuf.baseAddress
                    ctrl.u.host_update.notes_len = UInt16(notesBytes.count)
                    ctrl.u.host_update.notes = notesBuf.baseAddress
                    return encodeControl(&ctrl, capacity: cap)
                }
            }
        }
    }

    static func encodeHostUpdate(from payload: [String: Any]) -> Data? {
        guard let state = payload["state"] as? String,
              let code = hostUpdateStateCode(for: state) else { return nil }
        let progressPct: UInt8
        if let raw = payload["progress"] as? Double {
            progressPct = tr_wire_progress_to_pct(raw)
        } else if let num = payload["progress"] as? NSNumber {
            progressPct = tr_wire_progress_to_pct(num.doubleValue)
        } else {
            progressPct = 255
        }
        let available = (payload["available"] as? String) ?? ""
        let error = (payload["error"] as? String) ?? ""
        let notes = (payload["notes"] as? String) ?? ""
        return encodeHostUpdate(stateCode: code, progressPct: progressPct, available: available, error: error, notes: notes)
    }

    private static func decodeUTF8(_ ptr: UnsafePointer<UInt8>?, count: Int) -> String? {
        if count == 0 { return "" }
        guard let ptr else { return nil }
        return String(bytes: UnsafeBufferPointer(start: ptr, count: count), encoding: .utf8)
    }

    static func decode(_ data: Data) -> BinaryControlFrame? {
        guard !data.isEmpty else { return nil }
        return data.withUnsafeBytes { raw -> BinaryControlFrame? in
            guard let base = raw.baseAddress?.assumingMemoryBound(to: UInt8.self) else { return nil }
            var ctrl = tr_wire_control_t()
            guard tr_wire_parse_control(base, raw.count, &ctrl) else { return nil }
            switch Int(ctrl.op) {
            case TR_WIRE_OP_CURSOR_EMBEDDED:
                return .cursorEmbedded(ctrl.u.cursor_embedded)
            case TR_WIRE_OP_CURSOR_SHAPE:
                guard let shape = decodeUTF8(ctrl.u.cursor_shape.utf8, count: Int(ctrl.u.cursor_shape.len)) else {
                    return nil
                }
                return .cursorShape(shape)
            case TR_WIRE_OP_CLIPBOARD_TEXT:
                if ctrl.u.clipboard_text.fetch {
                    return .clipboardText(fetch: true, text: "")
                }
                guard let text = decodeUTF8(ctrl.u.clipboard_text.utf8, count: Int(ctrl.u.clipboard_text.len)) else {
                    return nil
                }
                return .clipboardText(fetch: false, text: text)
            case TR_WIRE_OP_CLIPBOARD_FILE:
                let count = Int(ctrl.u.clipboard_file.count)
                var files: [ClipboardFileRecord] = []
                files.reserveCapacity(count)
                let ok = withUnsafePointer(to: &ctrl.u.clipboard_file.files) { tuplePtr -> Bool in
                    let recs = UnsafeRawPointer(tuplePtr).assumingMemoryBound(to: tr_wire_clip_file_t.self)
                    for idx in 0..<count {
                        let rec = recs[idx]
                        guard let token = decodeUTF8(rec.token, count: Int(rec.token_len)),
                              let name = decodeUTF8(rec.name, count: Int(rec.name_len)) else {
                            return false
                        }
                        files.append(ClipboardFileRecord(size: rec.size, token: token, name: name))
                    }
                    return true
                }
                return ok && !files.isEmpty ? .clipboardFile(files) : nil
            case TR_WIRE_OP_SAS_RESULT:
                return .sasResult(ctrl.u.sas_ok)
            case TR_WIRE_OP_CLIPBOARD_RICH:
                return .clipboardRich
            case TR_WIRE_OP_HOST_UPDATE:
                let u = ctrl.u.host_update
                guard let available = decodeUTF8(u.avail, count: Int(u.avail_len)),
                      let error = decodeUTF8(u.err, count: Int(u.err_len)),
                      let notes = decodeUTF8(u.notes, count: Int(u.notes_len)) else {
                    return nil
                }
                return .hostUpdate(
                    stateCode: u.state_code,
                    progressPct: u.progress_pct,
                    available: available,
                    error: error,
                    notes: notes
                )
            default:
                return nil
            }
        }
    }
}
