// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "Dracua",
    platforms: [.macOS(.v15)],
    products: [
        .library(name: "DracuaAppCore", targets: ["DracuaAppCore"]),
        .executable(name: "DracuaApp", targets: ["DracuaApp"]),
    ],
    targets: [
        .target(name: "DracuaAppCore"),
        .executableTarget(name: "DracuaApp", dependencies: ["DracuaAppCore"]),
        .testTarget(name: "DracuaAppTests", dependencies: ["DracuaAppCore"]),
    ],
    swiftLanguageModes: [.v6]
)
