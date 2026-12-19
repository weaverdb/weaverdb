package org.weaverdb;

import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;

/**
 * OS/arch normalization used by the native loader and jar layout.
 */
public class NativePlatformTest {

    @Test
    public void linuxX86_64Aliases() {
        Assertions.assertEquals("linux-x86_64", NativeLoader.platformId("Linux", "amd64"));
        Assertions.assertEquals("linux-x86_64", NativeLoader.platformId("Linux", "x86_64"));
    }

    @Test
    public void linuxAarch64Aliases() {
        Assertions.assertEquals("linux-aarch64", NativeLoader.platformId("Linux", "aarch64"));
        Assertions.assertEquals("linux-aarch64", NativeLoader.platformId("Linux", "arm64"));
    }

    @Test
    public void macosAarch64Aliases() {
        Assertions.assertEquals("macos-aarch64", NativeLoader.platformId("Mac OS X", "aarch64"));
        Assertions.assertEquals("macos-aarch64", NativeLoader.platformId("Darwin", "arm64"));
    }

    @Test
    public void unsupportedPlatformNamesOsAndArch() {
        UnsatisfiedLinkError windows = Assertions.assertThrows(UnsatisfiedLinkError.class,
                () -> NativeLoader.platformId("Windows 11", "amd64"));
        Assertions.assertTrue(windows.getMessage().contains("Windows 11"), windows.getMessage());
        Assertions.assertTrue(windows.getMessage().contains("amd64"), windows.getMessage());
        Assertions.assertTrue(windows.getMessage().contains("linux-x86_64"), windows.getMessage());

        UnsatisfiedLinkError macIntel = Assertions.assertThrows(UnsatisfiedLinkError.class,
                () -> NativeLoader.platformId("Mac OS X", "x86_64"));
        Assertions.assertTrue(macIntel.getMessage().contains("macos-aarch64"), macIntel.getMessage());

        UnsatisfiedLinkError linuxArm32 = Assertions.assertThrows(UnsatisfiedLinkError.class,
                () -> NativeLoader.platformId("Linux", "arm"));
        Assertions.assertTrue(linuxArm32.getMessage().contains("arm"), linuxArm32.getMessage());
    }

    @Test
    public void runningPlatformIsSupported() {
        String platform = NativeLoader.platformId();
        Assertions.assertTrue(NativeLoader.isSupportedPlatform(platform), platform);
    }
}
