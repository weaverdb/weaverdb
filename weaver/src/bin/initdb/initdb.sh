#!/bin/sh
#-------------------------------------------------------------------------
#
# initdb.sh--
#     Create (initialize) a WeaverDB database system.  
# 
#     A database system is a collection of WeaverDB databases all managed
#     by the same postmaster.  
#
#     To create the database system, we create the directory that contains
#     all its data, create the files that hold the global classes, create
#     a few other control files for it, and create one database:  the
#     template database.
#
#     The template database is an ordinary WeaverDB database.  Its data
#     never changes, though.  It exists to make it easy for WeaverDB to 
#     create other databases -- it just copies.
#
#     Optionally, we can skip creating the database system and just create
#     (or replace) the template database.
#
#     To create all those classes, we run the weaverdb (backend) program and
#     feed it data from bki files that are in the WeaverDB library directory.
#
# Copyright (c) 1994, Regents of the University of California
#
#
#
#-------------------------------------------------------------------------

exit_nicely(){
    stty echo > /dev/null 2>&1
    echo
    echo "$CMDNAME failed."
    if [ "$noclean" -eq 0 ]; then
        echo "Removing $WEAVERDATA."
        rm -rf "$WEAVERDATA" || echo "Failed."
        echo "Removing temp file $TEMPFILE."
        rm -rf "$TEMPFILE" || echo "Failed."
    else
        echo "Data directory $WEAVERDATA will not be removed at user's request."
    fi
    exit 1
}


CMDNAME=`basename $0`

if [ "$TMPDIR" ]; then
    TEMPFILE="$TMPDIR/initdb.$$"
else
    TEMPFILE="/tmp/initdb.$$"
fi


# Check for echo -n vs echo \c
if echo '\c' | grep -s c >/dev/null 2>&1
then
    ECHO_N="echo -n"
    ECHO_C=""
else
    ECHO_N="echo"
    ECHO_C='\c'
fi


#
# Find out where we're located
#
if echo "$0" | grep '/' > /dev/null 2>&1 
then
        # explicit dir name given
        WEAVERPATH=`echo $0 | sed 's,/[^/]*$,,'`       # (dirname command is not portable)
else
        # look for it in PATH ('which' command is not portable)
        for dir in `echo "$PATH" | sed 's/:/ /g'`
	do
                # empty entry in path means current dir
                [ -z "$dir" ] && dir='.'
                if [ -f "$dir/$CMDNAME" ]
		then
                        WEAVERPATH="$dir"
                        break
                fi
        done
fi

# Check if needed programs actually exist in path
for prog in weaverdb weaver_version weaver_id
do
        if [ ! -x "$WEAVERPATH/$prog" ]
	then
                echo "The program $prog needed by $CMDNAME could not be found. It was"
                echo "expected at:"
                echo "    $WEAVERPATH/$prog"
                echo "If this is not the correct directory, please start $CMDNAME"
                echo "with a full search path. Otherwise make sure that the program"
                echo "was installed successfully."
                exit 1
        fi
done


# Gotta wait for weaver_id existence check above
EffectiveUser=`$WEAVERPATH/weaver_id -n -u`
if [ -z "$EffectiveUser" ]; then
    echo "Could not determine current user name. You are really hosed."
    exit 1
fi

if [ `$WEAVERPATH/weaver_id -u` -eq 0 ]
then
    echo "You cannot run $CMDNAME as root. Please log in (using, e.g., 'su')"
    echo "as the (unprivileged) user that will own the server process."
    exit 1
fi


# 0 is the default (non-)encoding
MULTIBYTEID=0
# This is placed here by configure --enable-multibyte[=XXX].
MULTIBYTE=__MULTIBYTE__

# Set defaults:
debug=0
noclean=0
template_only=0
show_setting=0
anonymous=0

# Note: There is a single compelling reason that the name of the database
#       superuser be the same as the Unix user owning the server process:
#       The single user weaverdb backend will only connect as the database
#       user with the same name as the Unix user running it. That's
#       a security measure.
WEAVER_SUPERUSERNAME="$EffectiveUser"
WEAVER_SUPERUSERID=`$WEAVERPATH/weaver_id -u`

while [ "$#" -gt 0 ]
do
    case "$1" in
        --help|-\?)
                usage=t
                break
                ;;
        --debug|-d)
                debug=1
                echo "Running with debug mode on."
                ;;
        --show|-s)
        	show_setting=1
        	;;        
        --noclean|-n)
                noclean=1
                echo "Running with noclean mode on. Mistakes will not be cleaned up."
                ;;
        --template|-t)
                template_only=1
                echo "Updating template1 database only."
                ;;
# The sysid of the database superuser. Can be freely changed.
        --sysid|-i)
                WEAVER_SUPERUSERID="$2"
                shift;;
        --sysid=*)
                WEAVER_SUPERUSERID=`echo $1 | sed 's/^--sysid=//'`
                ;;
        -i*)
                WEAVER_SUPERUSERID=`echo $1 | sed 's/^-i//'`
                ;;
# The default password of the database superuser.
# Make initdb prompt for the default password of the database superuser.
        --pwprompt|-W)
                PwPrompt=1
                ;;
# Directory where to install the data. No default, unless the environment
# variable WEAVERDATA is set.
        --weaverdata|-D)
                WEAVERDATA="$2"
                shift;;
        --weaverdata=*)
                WEAVERDATA=`echo $1 | sed 's/^--weaverdata=//'`
                ;;
        -D*)
                WEAVERDATA=`echo $1 | sed 's/^-D//'`
                ;;
# The directory where the database templates are stored (traditionally in
# $prefix/lib). This is now autodetected for the most common layouts.
        --weaverlib|-L)
                WEAVERLIB="$2"
                shift;;
        --weaverlib=*)
                WEAVERLIB=`echo $1 | sed 's/^--weaverlib=//'`
                ;;
        -L*)
                WEAVERLIB=`echo $1 | sed 's/^-L//'`
                ;;
# The encoding of the template1 database. Defaults to what you chose
# at configure time. (see above)
        --encoding|-E)
                MULTIBYTE="$2"
                shift;;
        --encoding=*)
                MULTIBYTE=`echo $1 | sed 's/^--encoding=//'`
                ;;
        --anonymous|-a)
                anonymous=1
                WEAVER_SUPERUSERNAME="anonymous"
                WEAVER_SUPERUSERID=0
                echo "Setting up anonymous database"
                ;;
        -E*)
                MULTIBYTE=`echo $1 | sed 's/^-E//'`
                ;;
	-*)
		echo "$CMDNAME: invalid option: $1"
		echo "Try -? for help."
		exit 1
		;;
        *)
                WEAVERDATA=$1
                ;;
    esac
    shift
done

if [ "$usage" ]; then
        echo "initdb initialized a WeaverDB database."
 	echo
 	echo "Usage:"
        echo "  $CMDNAME [options] datadir"
 	echo
        echo "Options:"
        echo " [-D, --weaverdata] <datadir>     Location for this database"
        echo "  -W, --pwprompt              Prompt for a password for the new superuser's"
 	if [ -n "$MULTIBYTE" ]
	then 
 		echo "  -E, --encoding <encoding>   Set the default multibyte encoding for new databases"
	fi
        echo "  -i, --sysid <sysid>         Database sysid for the superuser"
        echo "Less commonly used options: "
        echo "  -L, --weaverlib <libdir>        Where to find the input files"
        echo "  -t, --template              Re-initialize template database only"
        echo "  -d, --debug                 Generate lots of debugging output"
        echo "  -n, --noclean               Do not clean up after errors"
 	echo
        echo "Report bugs to <weaver-bugs@postgresql.org>."
 	exit 0
fi

#-------------------------------------------------------------------------
# Resolve the multibyte encoding name
#-------------------------------------------------------------------------

if [ "$MULTIBYTE" ]
then
	MULTIBYTEID=`$WEAVERPATH/weaver_encoding $MULTIBYTE 2> /dev/null`
        if [ "$?" -ne 0 ]
	then
                echo "$CMDNAME: weaver_encoding failed"
                echo
                echo "Perhaps you did not configure WeaverDB for multibyte support or"
                echo "the program was not successfully installed."
                exit 1
        fi
	if [ -z "$MULTIBYTEID" ]
	then
		echo "$CMDNAME: $MULTIBYTE is not a valid encoding name"
		exit 1
	fi
fi


#-------------------------------------------------------------------------
# Make sure he told us where to build the database system
#-------------------------------------------------------------------------

if [ -z "$WEAVERDATA" ]
then
    echo "$CMDNAME: You must identify where the the data for this database"
    echo "system will reside.  Do this with either a --weaverdata invocation"
    echo "option or a WEAVERDATA environment variable."
    echo
    exit 1
fi

# The data path must be absolute, because the backend doesn't like
# '.' and '..' stuff. (Should perhaps be fixed there.)

echo "$WEAVERDATA" | grep '^/' > /dev/null 2>&1
if [ "$?" -ne 0 ]
then
    echo "$CMDNAME: data path must be specified as an absolute path"
    exit 1
fi


#-------------------------------------------------------------------------
# Find the input files
#-------------------------------------------------------------------------

if [ -z "$WEAVERLIB" ]
then
        for dir in "$WEAVERPATH/../lib" "$WEAVERPATH/../lib/weaver"
	do
                if [ -f "$dir/global1.bki.source" ]
		then
                        WEAVERLIB="$dir"
                        break
                fi
        done
fi

if [ -z "$WEAVERLIB" ]
then
        echo "$CMDNAME: Could not find the \"lib\" directory, that contains"
        echo "the files needed by initdb. Please specify it with the"
        echo "--weaverlib option."
        exit 1
fi


TEMPLATE="$WEAVERLIB"/local1_template1.bki.source
GLOBAL="$WEAVERLIB"/global1.bki.source

TEMPLATE_DESCR="$WEAVERLIB"/local1_template1.description
GLOBAL_DESCR="$WEAVERLIB"/global1.description

if [ "$show_setting" -eq 1 ]
then
	echo
	echo "The initdb setting:"
 	echo
 	echo "  DATADIR:        $WEAVERDATA"
 	echo "  WEAVERLIB:          $WEAVERLIB"
 	echo "  WEAVERPATH:         $WEAVERPATH"
 	echo "  TEMPFILE:       $TEMPFILE"
 	echo "  MULTIBYTE:      $MULTIBYTE"
 	echo "  MULTIBYTEID:    $MULTIBYTEID"
 	echo "  SUPERUSERNAME:  $WEAVER_SUPERUSERNAME"
 	echo "  SUPERUSERID:    $WEAVER_SUPERUSERID"
 	echo "  TEMPLATE:       $TEMPLATE"	 
	echo "  GLOBAL:         $GLOBAL"
	echo "  TEMPLATE_DESCR: $TEMPLATE_DESCR"
	echo "  GLOBAL_DESCR:   $GLOBAL_DESCR"
	echo 
	exit 0
fi

for PREREQ_FILE in "$TEMPLATE" "$GLOBAL"
do
    if [ ! -f "$PREREQ_FILE" ]
	then 
        echo "$CMDNAME does not find the file '$PREREQ_FILE'."
        echo "This means you have a corrupted installation or identified the"
        echo "wrong directory with the --weaverlib invocation option."
        exit 1
    fi
done

[ "$debug" -ne 0 ] && echo "$CMDNAME: Using $TEMPLATE as input to create the template database."

if [ "$template_only" -eq 0 ]
then
    [ "$debug" -ne 0 ] && echo "$CMDNAME: Using $GLOBAL as input to create the global classes."
fi

trap 'echo "Caught signal." ; exit_nicely' 1 2 3 15

# Let's go
echo "This database system will be initialized with username \"$WEAVER_SUPERUSERNAME\"."
echo "This user will own all the data files and must also own the server process."
echo

# -----------------------------------------------------------------------
# Create the data directory if necessary
# -----------------------------------------------------------------------

# umask must disallow access to group, other for files and dirs
umask 077

if [ -f "$WEAVERDATA"/WEAVER_VERSION ]
then
    if [ "$template_only" -eq 0 ]
    then
        echo "$CMDNAME: The file $WEAVERDATA/WEAVER_VERSION already exists."
        echo "This probably means initdb has already been run and the"
        echo "database system already exists."
        echo 
        echo "If you want to create a new database system, either remove"
        echo "the directory $WEAVERDATA or run initdb with a --weaverdata argument"
        echo "other than $WEAVERDATA."
        exit 1
    fi
else
    if [ ! -d "$WEAVERDATA" ]
	then
        echo "Creating database system directory $WEAVERDATA"
        mkdir "$WEAVERDATA" || exit_nicely
    else
        echo "Fixing permissions on pre-existing data directory $WEAVERDATA"
	chmod go-rwx "$WEAVERDATA" || exit_nicely
    fi

    if [ ! -d "$WEAVERDATA"/base ]
	then
        echo "Creating database system directory $WEAVERDATA/base"
        mkdir "$WEAVERDATA"/base || exit_nicely
    fi
    if [ ! -d "$WEAVERDATA"/weaver_xlog ]
    then
        echo "Creating database XLOG directory $WEAVERDATA/weaver_xlog"
        mkdir "$WEAVERDATA"/weaver_xlog || exit_nicely
    fi
fi

#----------------------------------------------------------------------------
# Create the template1 database
#----------------------------------------------------------------------------

rm -rf "$WEAVERDATA"/base/template1 || exit_nicely
mkdir "$WEAVERDATA"/base/template1 || exit_nicely

if [ "$debug" -eq 1 ]
then
    BACKEND_TALK_ARG="-d -W"
else
    BACKEND_TALK_ARG="-Q"
fi

BACKENDARGS="-boot -C -F -D$WEAVERDATA $BACKEND_TALK_ARG"
FIRSTRUN="-boot -x -C -F -D$WEAVERDATA $BACKEND_TALK_ARG"

echo "Creating template database in $WEAVERDATA/base/template1"
[ "$debug" -ne 0 ] && echo "Running: $WEAVERPATH/weaverdb $FIRSTRUN template1"

cat "$TEMPLATE" \
| sed -e "s/PGUID/$WEAVER_SUPERUSERID/g" \
| "$WEAVERPATH"/weaverdb $FIRSTRUN template1 \
|| exit_nicely

"$WEAVERPATH"/weaver_version "$WEAVERDATA"/base/template1 || exit_nicely

#----------------------------------------------------------------------------
# Create the global classes, if requested.
#----------------------------------------------------------------------------

if [ "$template_only" -eq 0 ]
then
    echo "Creating global relations in $WEAVERDATA/base"
    [ "$debug" -ne 0 ] && echo "Running: $WEAVERPATH/weaverdb $BACKENDARGS template1"

    cat "$GLOBAL" \
    | sed -e "s/WEAVERDB/$WEAVER_SUPERUSERNAME/g" \
          -e "s/PGUID/$WEAVER_SUPERUSERID/g" \
    | "$WEAVERPATH"/weaverdb $BACKENDARGS template1 \
    || exit_nicely

    "$WEAVERPATH"/weaver_version "$WEAVERDATA" || exit_nicely


    echo "Adding template1 database to weaver_database"

    echo "open weaver_database" > "$TEMPFILE"
    echo "insert (template1 $WEAVER_SUPERUSERID $MULTIBYTEID template1)" >> $TEMPFILE
    #echo "show" >> "$TEMPFILE"
    echo "close weaver_database" >> "$TEMPFILE"

    [ "$debug" -ne 0 ] && echo "Running: $WEAVERPATH/weaverdb $BACKENDARGS template1 < $TEMPFILE"

    "$WEAVERPATH"/weaverdb $BACKENDARGS template1 < "$TEMPFILE"
    # Gotta remove that temp file before exiting on error.
    retval="$?"
    rm -f "$TEMPFILE" || exit_nicely
    [ "$retval" -ne 0 ] && exit_nicely
fi

echo

PGSQL_OPT="-o /dev/null -O -F -Q -D$WEAVERDATA"

# Create a trigger so that direct updates to weaver_shadow will be written
# to the flat password file weaver_pwd
#echo "CREATE TRIGGER weaver_sync_weaver_pwd AFTER INSERT OR UPDATE OR DELETE ON weaver_shadow" \
#    "FOR EACH ROW EXECUTE PROCEDURE update_weaver_pwd()" \
#    | "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely

# needs to be done before alter user
#echo "REVOKE ALL on weaver_shadow FROM public" \
#	| "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely

# set up password
if [ "$PwPrompt" ]; then
    $ECHO_N "Enter new superuser password: "$ECHO_C
    stty -echo > /dev/null 2>&1
    read FirstPw
    stty echo > /dev/null 2>&1
    echo
    $ECHO_N "Enter it again: "$ECHO_C
    stty -echo > /dev/null 2>&1
    read SecondPw
    stty echo > /dev/null 2>&1
    echo
    if [ "$FirstPw" != "$SecondPw" ]; then
        echo "Passwords didn't match."
        exit_nicely
    fi
    echo "ALTER USER \"$WEAVER_SUPERUSERNAME\" WITH PASSWORD '$FirstPw'" \
	| "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely
    if [ ! -f $WEAVERDATA/weaver_pwd ]; then
        echo "The password file wasn't generated. Please report this problem."
        exit_nicely
    fi
    echo "Setting password"
fi


echo "Creating view weaver_user."
echo "CREATE VIEW weaver_user AS \
        SELECT \
            usename, \
            usesysid, \
            usecreatedb, \
            usetrace, \
            usesuper, \
            usecatupd, \
            '********'::text as passwd, \
            valuntil \
        FROM weaver_shadow" \
        | "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely

echo "Creating view weaver_rules."
echo "CREATE VIEW weaver_rules AS \
        SELECT \
           C.relname AS tablename, \
            R.rulename AS rulename, \
	    weaver_get_ruledef(R.rulename) AS definition \
	FROM weaver_rewrite R, weaver_class C \
	WHERE R.rulename !~ '^_RET' \
            AND C.oid = R.ev_class;" \
	| "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely

echo "Creating view weaver_views."
echo "CREATE VIEW weaver_views AS \
        SELECT \
            C.relname AS viewname, \
            weaver_get_userbyid(C.relowner) AS viewowner, \
            weaver_get_viewdef(C.relname) AS definition \
        FROM weaver_class C \
        WHERE C.relhasrules \
            AND	EXISTS ( \
                SELECT rulename FROM weaver_rewrite R \
                    WHERE ev_class = C.oid AND ev_type = '1' \
            )" \
	| "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely

echo "Creating view weaver_tables."
echo "CREATE VIEW weaver_tables AS \
        SELECT \
            C.relname AS tablename, \
	    weaver_get_userbyid(C.relowner) AS tableowner, \
	    C.relhasindex AS hasindexes, \
	    C.relhasrules AS hasrules, \
	    (C.reltriggers > 0) AS hastriggers \
        FROM weaver_class C \
        WHERE C.relkind IN ('r', 's') \
            AND NOT EXISTS ( \
                SELECT rulename FROM weaver_rewrite \
                    WHERE ev_class = C.oid AND ev_type = '1' \
            )" \
	| "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely

echo "Creating view weaver_indexes."
echo "CREATE VIEW weaver_indexes AS \
        SELECT \
            C.relname AS tablename, \
	    I.relname AS indexname, \
            weaver_get_indexdef(X.indexrelid) AS indexdef \
        FROM weaver_index X, weaver_class C, weaver_class I \
	WHERE C.oid = X.indrelid \
            AND I.oid = X.indexrelid" \
        | "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely

echo "Loading weaver_description."
echo "COPY weaver_description FROM STDIN" > $TEMPFILE
cat "$TEMPLATE_DESCR" >> $TEMPFILE
cat "$GLOBAL_DESCR" >> $TEMPFILE

cat $TEMPFILE \
	| "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely
rm -f "$TEMPFILE" || exit_nicely

#echo "Vacuuming database."
#echo "VACUUM ANALYZE" \
#	| "$WEAVERPATH"/weaverdb $PGSQL_OPT template1 > /dev/null || exit_nicely

echo
echo "Success. You can now interact with the database using:"
echo ""
echo "	$WEAVERPATH/weaverdb -D $WEAVERDATA template1"
echo

exit 0
