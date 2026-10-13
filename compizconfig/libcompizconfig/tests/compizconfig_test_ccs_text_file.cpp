#include <cstring>
#include <cstdlib>
#include <string>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

#include <gtest/gtest.h>
#include <gmock/gmock.h>

#include <boost/shared_ptr.hpp>
#include <boost/bind/bind.hpp>

#include <ccs.h>

#include "ccs_text_file_interface.h"
#include "ccs_text_file.h"
#include "compizconfig_ccs_text_file_mock.h"

#include <gtest_shared_characterwrapper.h>
#include <gtest_shared_autodestroy.h>

using namespace boost::placeholders;
using ::testing::_;
using ::testing::Return;
using ::testing::Eq;

class CCSTextFileTest :
    public ::testing::Test
{
};

namespace
{
    const std::string CCS_TEXT_FILE_TESTING_CONTENTS;
    const std::string CCS_TEXT_FILE_APPEND_CONTENTS;
}

MATCHER(BoolTrue, "Boolean True") { if (arg) return true; else return false; }

TEST(CCSTextFileTest, TestMock)
{
    boost::shared_ptr <CCSTextFile> textFile (AutoDestroy (ccsMockTextFileNew (&ccsDefaultObjectAllocator),
							   ccsTextFileUnref));
    CCSTextFileGMock *mock = reinterpret_cast <CCSTextFileGMock *> (ccsObjectGetPrivate (textFile));

    CharacterWrapper temporaryFileContents (strdup (CCS_TEXT_FILE_TESTING_CONTENTS.c_str ()));
    char             *temporaryFileContentsC = temporaryFileContents;

    EXPECT_CALL (*mock, readFromStart ()).WillOnce (Return (temporaryFileContentsC));
    EXPECT_CALL (*mock, appendString (Eq (CCS_TEXT_FILE_APPEND_CONTENTS))).WillOnce (Return (TRUE));
    EXPECT_CALL (*mock, free ());

    EXPECT_THAT (ccsTextFileReadFromStart (textFile.get ()), Eq (CCS_TEXT_FILE_TESTING_CONTENTS));
    EXPECT_THAT (ccsTextFileAppendString (textFile.get (), CCS_TEXT_FILE_APPEND_CONTENTS.c_str ()), BoolTrue ());
}

namespace
{
    std::string makeTempDir ()
    {
	char tmpl[] = "/tmp/ccs-text-file-XXXXXX";
	char *dir = mkdtemp (tmpl);
	return dir ? std::string (dir) : std::string ();
    }

    /* the descriptor this process has open on path, or -1 */
    int fdOpenOn (const std::string &path)
    {
	DIR *d = opendir ("/proc/self/fd");
	int found = -1;

	if (!d)
	    return -1;

	while (struct dirent *e = readdir (d))
	{
	    char link[PATH_MAX];
	    std::string entry = std::string ("/proc/self/fd/") + e->d_name;
	    ssize_t n = readlink (entry.c_str (), link, sizeof (link) - 1);

	    if (n <= 0)
		continue;
	    link[n] = '\0';
	    if (path == link)
		found = atoi (e->d_name);
	}

	closedir (d);
	return found;
    }
}

/* the upgrades file as compizconfig opens it: read and write, created */
TEST (CCSUnixTextFileTest, ReadAppendRead)
{
    std::string dir = makeTempDir ();
    ASSERT_FALSE (dir.empty ());
    std::string path = dir + "/done_upgrades";

    CCSTextFile *file = ccsUnixTextFileNew (path.c_str (), ReadWriteCreate, &ccsDefaultObjectAllocator);
    ASSERT_TRUE (file != NULL);

    char *empty = ccsTextFileReadFromStart (file);
    ASSERT_TRUE (empty != NULL);
    EXPECT_STREQ ("", empty);
    free (empty);

    EXPECT_TRUE (ccsTextFileAppendString (file, "first"));
    EXPECT_TRUE (ccsTextFileAppendString (file, "second"));

    char *contents = ccsTextFileReadFromStart (file);
    ASSERT_TRUE (contents != NULL);
    EXPECT_STREQ ("first\nsecond\n", contents);
    free (contents);

    ccsTextFileUnref (file);
    unlink (path.c_str ());
    rmdir (dir.c_str ());
}

/* A file whose size cannot be measured (a FIFO: not seekable) is not read.
 * Without the check the read is asked for SIZE_MAX-like lengths: a build
 * with _FORTIFY_SOURCE aborts, one without blocks (the alarm ends it). */
TEST (CCSUnixTextFileTest, UnseekableFileIsNotRead)
{
    std::string dir = makeTempDir ();
    ASSERT_FALSE (dir.empty ());
    std::string path = dir + "/done_upgrades";
    ASSERT_EQ (0, mkfifo (path.c_str (), 0600));

    EXPECT_EXIT ({
	alarm (5);
	CCSTextFile *file = ccsUnixTextFileNew (path.c_str (), ReadWriteCreate, &ccsDefaultObjectAllocator);
	if (!file)
	    _exit (2);
	char *contents = ccsTextFileReadFromStart (file);
	_exit (contents == NULL ? 0 : 1);
    }, ::testing::ExitedWithCode (0), "");

    unlink (path.c_str ());
    rmdir (dir.c_str ());
}

/* A file whose descriptor was closed under it is not read either. */
TEST (CCSUnixTextFileTest, ClosedDescriptorIsNotRead)
{
    std::string dir = makeTempDir ();
    ASSERT_FALSE (dir.empty ());
    std::string path = dir + "/done_upgrades";

    EXPECT_EXIT ({
	alarm (5);
	CCSTextFile *file = ccsUnixTextFileNew (path.c_str (), ReadWriteCreate, &ccsDefaultObjectAllocator);
	if (!file)
	    _exit (2);
	int fd = fdOpenOn (path);
	if (fd < 0)
	    _exit (3);
	close (fd);
	char *contents = ccsTextFileReadFromStart (file);
	/* no unref: the stream would close the descriptor again */
	_exit (contents == NULL ? 0 : 1);
    }, ::testing::ExitedWithCode (0), "");

    unlink (path.c_str ());
    rmdir (dir.c_str ());
}
