package org.weaverdb;

import org.junit.jupiter.api.Assertions;
import org.junit.jupiter.api.Test;

/**
 * Platform-id checks on the Java 21 test JVM.
 */
public class NativePlatformConnect21Test {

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
    }

    @Test
    public void unsupportedPlatformNamesOsAndArch() {
        UnsatisfiedLinkError error = Assertions.assertThrows(UnsatisfiedLinkError.class,
                () -> NativeLoader.platformId("Windows 11", "aarch64"));
        Assertions.assertTrue(error.getMessage().contains("Windows 11"), error.getMessage());
        Assertions.assertTrue(error.getMessage().contains("windows-x86_64"), error.getMessage());
    }

    @Test
    public void runningPlatformIsSupported() {
        Assertions.assertTrue(NativeLoader.isSupportedPlatform(NativeLoader.platformId()));
    }
}
