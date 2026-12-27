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
    public void windowsX86_64Aliases() {
        Assertions.assertEquals("windows-x86_64", NativeLoader.platformId("Windows 11", "amd64"));
        Assertions.assertEquals("windows-x86_64", NativeLoader.platformId("Windows 10", "x86_64"));
    }

    @Test
    public void unsupportedPlatformNamesOsAndArch() {
        UnsatisfiedLinkError windowsArm = Assertions.assertThrows(UnsatisfiedLinkError.class,
                () -> NativeLoader.platformId("Windows 11", "aarch64"));
        Assertions.assertTrue(windowsArm.getMessage().contains("Windows 11"), windowsArm.getMessage());
        Assertions.assertTrue(windowsArm.getMessage().contains("aarch64"), windowsArm.getMessage());
        Assertions.assertTrue(windowsArm.getMessage().contains("windows-x86_64"), windowsArm.getMessage());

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
