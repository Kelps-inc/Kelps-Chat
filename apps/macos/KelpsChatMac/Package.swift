// swift-tools-version: 6.0

import PackageDescription

let package = Package(
    name: "KelpsChatMac",
    platforms: [
        .macOS(.v14)
    ],
    products: [
        .executable(name: "KelpsChatMac", targets: ["KelpsChatMac"])
    ],
    targets: [
        .executableTarget(
            name: "KelpsChatMac",
            path: "Sources/KelpsChatMac"
        )
    ]
)
