package org.psprecomp.setup;

/**
 * The install engine (setup/android_engine.cpp in libsetupcore.so): the same install logic as the desktop wizard (setup/install.cpp) for
 * the Java pages. Plans, process running (one step at a time), progress, install.ini, the updater's command lines. Options travel as
 * "key=value" lines (the install.ini format); plans, progress and update answers as JSON.
 */
final class Engine {
    /** A standalone headset gets the VR app. Meta's are the only ones it was made for (Quest 3 and 3S). */
    static final boolean HEADSET = isHeadset(android.os.Build.MANUFACTURER);
    /** The app that is built and installed here. */
    static final String GAME_PACKAGE = HEADSET ? "org.psprecomp.vr" : "org.psprecomp.game";
    static final String GAME_NAME = HEADSET ? "Dissidia 012 VR" : "Dissidia 012";

    static boolean isHeadset(String maker) {
        return "Oculus".equalsIgnoreCase(maker) || "Meta".equalsIgnoreCase(maker);
    }

    static {
        try {   // before the library: the engine and the build tools it starts read it (setup/install.cpp android_package)
            android.system.Os.setenv("PSPRECOMP_ANDROID_PACKAGE", GAME_PACKAGE, true);
        } catch (android.system.ErrnoException e) {
            throw new RuntimeException(e);
        }
        System.loadLibrary("setupcore");
    }

    interface ProgressCb {
        void onProgress(double f);
    }

    static native String bootstrap(String nativeLibDir, String filesDir, ProgressCb cb);
    static native String layoutProblem();
    static native boolean feature(String name);
    static native String payloadFingerprint();
    /** The installed game part's version ("" = none yet: the app downloads one first). */
    static native String gamePartVersion();
    /** Unpacks a downloaded, verified game part zip and switches to it (the old one stays in use on failure). "" or why not. */
    static native String installPart(String zip, ProgressCb cb);
    static native String gameDir();
    /** The game's disc files are still on the device (the game folder, or an older install's work folder). */
    static native boolean discPresent(String work);
    static native String releaseRoot();
    /** Reset game settings in the game folder (settings.ini + downloaded GPU drivers). Returns "ok:message" or "fail:message". */
    static native String resetSettings(String gameDir);
    static native String loadState(String file);
    static native boolean saveState(String file, String text);
    static native String plan(String kind, String iso, String workdir, String options, String installedOptions);
    static native String extrasJson();
    // an extra is not offered, and why (the app's source check, SetupActivity.checkSources); setup/extras.h set_extra_problem
    static native void setExtraProblem(String key, String why);
    static native String[] extrasNeedingDisc(String options, String installedOptions);
    static native String discProblem(String extraKey, String path);
    static native String startStep(int i);
    static native String[] readLines();
    static native boolean busy();
    static native int exitCode();
    static native void kill();
    static native void noteDownload(double fraction, String detail);
    static native String progress();
    static native void clearError();
    /** update_check.py check (android/setup/updater/): current = the installed game part's version. */
    static native String[] checkArgv(String manifest, String sig, String current);
    static native String[] verifyArgv(String file, String sha256, long size);
    static native String[] runTool(String[] argv, String workdir, int timeoutMs);
    static native void inheritFd(int fd);
    static native long freeSpace(String path);
    // free space an install / the extras need (setup/install.cpp needed_bytes) and the failure text when `workdir` has less ("" = enough)
    static native long neededBytes(String options, String workdir, boolean extrasOnly);
    static native String spaceProblem(String workdir, long need);
    // why a step failed, in words: { kind, title, text } (setup/install.cpp explain_failure)
    static native String[] explainFailure(String step, String stage, String error, String tail, String workdir, int code, boolean cancelled);
    // the disc an extra needs, looked for in the folder of the first image (a real path): "" = none
    static native String findExtraDisc(String key, String nearFile);
    /** The installed extras whose update in this release needs their disc picked again (keys); blocking, call from a worker thread. */
    static native String[] extrasNeedingUpdateDisc(String workdir);
    // Report an issue (the game's psp_report.cpp): files = rel, path, rel, path ...; facts = key, value ...
    static native String[] reportPreview(String version, String spaceDir, String[] files, String[] facts);
    static native String reportBuild(String version, String spaceDir, String[] files, String[] facts, String title, String desc, String outZip);
    static native String reportSign(String time, String zipFile);

    private Engine() {}
}
