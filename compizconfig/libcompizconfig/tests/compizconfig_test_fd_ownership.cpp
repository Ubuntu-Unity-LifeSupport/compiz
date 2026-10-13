/*
 * Every descriptor libcompizconfig opens is closed exactly once.
 *
 * A second close of the same number is not harmless: in a process where
 * other threads open files (the gsettings backend's dconf and GDBus
 * threads), the number may already belong to another file, and closing it
 * takes that file away from its owner.
 *
 * This test program counts close() calls that fail with EBADF and fclose()
 * calls on a stream whose descriptor is already closed. It interposes
 * close() and fclose() for the whole process, so it is a program of its
 * own and each test resets the counters right before the call it checks.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <fstream>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

#include <ccs.h>

extern "C"
{
    /* not in a public header; exported by libcompizconfig */
    int iniparser_setstr (IniDictionary *ini, char *entry, char *val);
}

namespace
{
    int closeEBADF;
    int staleFclose;

    void resetCounters ()
    {
	closeEBADF = 0;
	staleFclose = 0;
    }

    std::string readFile (const std::string &path)
    {
	std::ifstream in (path.c_str ());
	std::stringstream ss;
	ss << in.rdbuf ();
	return ss.str ();
    }

    std::string makeTempDir ()
    {
	char tmpl[] = "/tmp/ccs-fd-ownership-XXXXXX";
	char *dir = mkdtemp (tmpl);
	return dir ? std::string (dir) : std::string ();
    }
}

extern "C" int
close (int fd)
{
    long ret = syscall (SYS_close, fd);

    if (ret < 0 && errno == EBADF)
	++closeEBADF;

    return (int) ret;
}

extern "C" int
fclose (FILE *f)
{
    static int (*realFclose) (FILE *);

    if (!realFclose)
	realFclose = (int (*) (FILE *)) dlsym (RTLD_NEXT, "fclose");

    int savedErrno = errno;

    if (fcntl (fileno (f), F_GETFD) == -1 && errno == EBADF)
	++staleFclose;

    errno = savedErrno;
    return realFclose (f);
}

class CCSFdOwnership :
    public ::testing::Test
{
    public:

	void SetUp ()
	{
	    dir = makeTempDir ();
	    ASSERT_FALSE (dir.empty ());
	}

	std::string dir;
};

/* the dump with sections: lock, fdopen, write, fclose */
TEST_F (CCSFdOwnership, IniSaveWithSectionsClosesOnce)
{
    std::string file = dir + "/sections.ini";
    IniDictionary *d = ccsIniNew ();

    ccsIniSetString (d, "general", "profile", "unity");

    resetCounters ();
    ccsIniSave (d, file.c_str ());
    int ebadf = closeEBADF;
    int stale = staleFclose;

    ccsIniClose (d);

    EXPECT_EQ (0, ebadf);
    EXPECT_EQ (0, stale);

    std::string contents = readFile (file);
    EXPECT_NE (std::string::npos, contents.find ("[general]"));
    EXPECT_NE (std::string::npos, contents.find ("profile = unity"));
}

/* The dump of a dictionary without sections. iniparser counts every key
 * without a ':' as a section, so this one has a "section:key" entry and no
 * entry for the section itself. */
TEST_F (CCSFdOwnership, IniSaveWithoutSectionsClosesOnce)
{
    std::string file = dir + "/flat.ini";
    IniDictionary *d = ccsIniNew ();

    iniparser_setstr (d, (char *) "general:profile", (char *) "unity");

    resetCounters ();
    ccsIniSave (d, file.c_str ());
    int ebadf = closeEBADF;
    int stale = staleFclose;

    ccsIniClose (d);

    EXPECT_EQ (0, ebadf);
    EXPECT_EQ (0, stale);
    EXPECT_NE (std::string::npos, readFile (file).find ("general:profile = unity"));
    EXPECT_EQ (std::string::npos, readFile (file).find ("[general]"));
}

/* The plugin metadata cache: the first context writes the .pb, the second
 * reads it. The cache directory is kept in a process global, so this runs
 * in a child of its own with the environment set before the first context. */
TEST_F (CCSFdOwnership, MetadataCacheClosesOnce)
{
    std::string meta = dir + "/meta";
    std::string cache = dir + "/cache";
    std::string home = dir + "/home";

    ASSERT_EQ (0, mkdir (meta.c_str (), 0700));
    ASSERT_EQ (0, mkdir (cache.c_str (), 0700));
    ASSERT_EQ (0, mkdir (home.c_str (), 0700));

    std::ofstream xml ((meta + "/fdtest.xml").c_str ());
    xml << "<?xml version=\"1.0\"?>\n"
	   "<compiz>\n"
	   "  <plugin name=\"fdtest\" useBcop=\"false\">\n"
	   "    <_short>fd test</_short>\n"
	   "    <_long>fd test</_long>\n"
	   "    <category>Utility</category>\n"
	   "    <options>\n"
	   "      <option name=\"foo\" type=\"bool\"><_short>Foo</_short>"
	   "<_long>Foo</_long><default>false</default></option>\n"
	   "    </options>\n"
	   "  </plugin>\n"
	   "</compiz>\n";
    xml.close ();

    EXPECT_EXIT ({
	setenv ("HOME", home.c_str (), 1);
	setenv ("XDG_CACHE_HOME", cache.c_str (), 1);
	setenv ("XDG_CONFIG_HOME", (home + "/.config").c_str (), 1);
	setenv ("COMPIZ_METADATA_PATH", meta.c_str (), 1);
	setenv ("LIBCOMPIZCONFIG_BACKEND_PATH", INI_BACKEND_DIR, 1);

	resetCounters ();
	CCSContext *first = ccsContextNew (0, &ccsDefaultInterfaceTable);
	if (first)
	    ccsFreeContext (first);
	CCSContext *second = ccsContextNew (0, &ccsDefaultInterfaceTable);
	if (second)
	    ccsFreeContext (second);

	struct stat pb;
	bool cached = stat ((cache + "/compizconfig-1/fdtest.pb").c_str (), &pb) == 0;

	fprintf (stderr, "close EBADF %d, fclose on a closed descriptor %d, cache %s\n",
		 closeEBADF, staleFclose, cached ? "written" : "missing");
	_exit (closeEBADF == 0 && staleFclose == 0 && cached ? 0 : 1);
    }, ::testing::ExitedWithCode (0), "");
}
