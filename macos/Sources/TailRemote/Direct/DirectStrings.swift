extension AppLanguage {
    static let pairKeys = [
        "pair.title", "pair.body", "pair.once", "pair.trust", "pair.deny", "pair.revoke", "pair.revokeFailed"
    ]

    static let pairStrings = [
        "en": [
            "Allow \"{name}\" to control this Mac?",
            "IP: {ip}\nDenying blocks this IP until TailRemote restarts.",
            "Allow Once", "Always Trust", "Deny", "Revoke Trust",
            "Couldn’t remove this device from the trusted list."
        ],
        "zh-Hans": [
            "允许“{name}”控制这台 Mac 吗？",
            "IP：{ip}\n拒绝将屏蔽此 IP，直到 TailRemote 重启。",
            "允许一次", "始终信任", "拒绝", "撤销信任",
            "无法将此设备从信任列表中移除。"
        ],
        "zh-Hant": [
            "允許「{name}」控制這台 Mac 嗎？",
            "IP：{ip}\n拒絕後將封鎖此 IP，直到 TailRemote 重新啟動。",
            "允許一次", "永遠信任", "拒絕", "撤銷信任",
            "無法從信任清單中移除此裝置。"
        ],
        "ja": [
            "「{name}」によるこのMacの操作を許可しますか？",
            "IP：{ip}\n拒否すると、TailRemoteを再起動するまでこのIPアドレスをブロックします。",
            "今回のみ許可", "常に信頼", "拒否", "信頼を取り消す",
            "このデバイスを信頼済みリストから削除できませんでした。"
        ],
        "ko": [
            "‘{name}’이(가) 이 Mac을 제어하도록 허용하시겠습니까?",
            "IP: {ip}\n거부하면 TailRemote를 다시 시작할 때까지 이 IP가 차단됩니다.",
            "한 번만 허용", "항상 신뢰", "거부", "신뢰 취소",
            "신뢰하는 기기 목록에서 이 기기를 삭제할 수 없습니다."
        ],
        "de": [
            "Darf „{name}“ diesen Mac steuern?",
            "IP: {ip}\nWenn du ablehnst, bleibt diese IP bis zum Neustart von TailRemote gesperrt.",
            "Einmal erlauben", "Immer vertrauen", "Ablehnen", "Vertrauen widerrufen",
            "Das Gerät konnte nicht aus der Liste der vertrauenswürdigen Geräte entfernt werden."
        ],
        "fr": [
            "Autoriser « {name} » à contrôler ce Mac ?",
            "IP : {ip}\nUn refus bloque cette adresse IP jusqu’au redémarrage de TailRemote.",
            "Autoriser une fois", "Toujours faire confiance", "Refuser", "Révoquer la confiance",
            "Impossible de retirer cet appareil de la liste des appareils de confiance."
        ],
        "es": [
            "¿Permitir que «{name}» controle este Mac?",
            "IP: {ip}\nSi rechazas la solicitud, esta IP quedará bloqueada hasta que se reinicie TailRemote.",
            "Permitir una vez", "Confiar siempre", "Rechazar", "Dejar de confiar",
            "No se pudo quitar el dispositivo de la lista de confianza."
        ],
        "pt": [
            "Permitir que “{name}” controle este Mac?",
            "IP: {ip}\nSe você recusar, este IP ficará bloqueado até que o TailRemote seja reiniciado.",
            "Permitir uma vez", "Confiar sempre", "Recusar", "Deixar de confiar",
            "Não foi possível remover este dispositivo da lista de dispositivos confiáveis."
        ]
    ]
}
