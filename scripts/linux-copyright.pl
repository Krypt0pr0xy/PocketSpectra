#!/usr/bin/perl
# SPDX-License-Identifier: GPL-2.0-or-later
# Writes /usr/share/doc/pocketspectra/copyright of the Linux package (scripts/build-linux.sh) from
# app/src/main/assets/licenses.json: the app's own licence and, for every component the package
# contains (those without "platform" and those of the platform "linux"), its name, version,
# licence, copyright lines and notice, as the licences screen of the app shows them.
# The licence texts (LICENSES/) and the components' own notices (assets/notices/) are installed
# next to the file; the entries name them.
# Usage: linux-copyright.pl <repository> <version> [<release file of the packaged Java runtime>
#        [<release file of the JDK it was made from>]] > copyright
# Needs only what dpkg-dev brings along (perl with JSON::PP).
use strict;
use warnings;
use JSON::PP;

my ($root, $version, $release, $jdk_release) = @ARGV;
die "usage: $0 <repository> <version> [<runtime release file> [<JDK release file>]]\n" unless defined $version;
open(my $in, '<:raw', "$root/app/src/main/assets/licenses.json") or die "licenses.json: $!\n";
my $lic = JSON::PP->new->utf8->decode(do { local $/; <$in> });
close $in;
binmode STDOUT, ':encoding(UTF-8)';
my $doc = '/usr/share/doc/pocketspectra';

# The Java runtime really packaged: jlink leaves JAVA_VERSION in its "release" file. Who built the
# JDK and from which source (IMPLEMENTOR, JAVA_RUNTIME_VERSION, SOURCE) is in the "release" file of
# the JDK; it counts only when it is the same version.
sub release_file {
    my %v;
    if (defined $_[0] && open(my $r, '<', $_[0])) {
        while (<$r>) { $v{$1} = $2 if /^(\w+)="?(.*?)"?\s*$/ }
        close $r;
    }
    return %v;
}
my %rel = release_file($release);
my %jdk = release_file($jdk_release);
%rel = (%jdk, %rel) if defined $rel{JAVA_VERSION} && ($jdk{JAVA_VERSION} // '') eq $rel{JAVA_VERSION};

my $p = $lic->{project};
print "$p->{name} $version\n";
print "Source: $p->{source}\n";
print "Copyright: the authors of $p->{name}, as the Git history of the source names them\n";
print "License: $p->{license} (text: $doc/LICENSES/$lic->{texts}{$p->{license}})\n\n";
print "$p->{name}'s own code is under GPL-2.0-or-later. The package as a whole is under\n";
print "$p->{license}, because some of the components in it are. The components and\n";
print "their licences follow. Licence texts: $doc/LICENSES/. The components'\n";
print "own notices, word for word: $doc/notices/.\n";

my @kinds = (
    [app => 'Part of the application (in libpocketspectra.so or the Java code)'],
    [tool => 'Programs that come with it'],
    [library => 'Libraries'],
    [data => 'Data'],
);
my $count = 0;
for my $k (@kinds) {
    my @list = grep { $_->{kind} eq $k->[0] && ($_->{platform} // 'linux') eq 'linux' } @{ $lic->{components} };
    next unless @list;
    print "\n\n$k->[1]\n", '=' x length($k->[1]), "\n";
    for my $c (@list) {
        $count++;
        print "\n$c->{name}\n";
        print "  Version: $c->{version}\n" if $c->{version} ne "\x{2013}";
        if ($c->{id} eq 'openjdk' && defined $rel{JAVA_VERSION}) {
            print "  In this package: ", join(', ', "version $rel{JAVA_VERSION}",
                map { defined $rel{ $_->[1] } ? "$_->[0] $rel{ $_->[1] }" : () }
                    ['built by', 'IMPLEMENTOR'], ['build', 'JAVA_RUNTIME_VERSION'], ['source', 'SOURCE']), "\n";
        }
        print "  Source: $c->{url}\n";
        my @texts;
        for my $id (grep { !/^(AND|OR|WITH)$/ } split /[\s()]+/, $c->{license}) {
            next if $id eq '' || $id =~ /^LicenseRef-/;
            my $file = $lic->{texts}{$id} or die "$c->{id}: no licence text for $id\n";
            -s "$root/LICENSES/$file" or die "$c->{id}: LICENSES/$file is missing\n";
            push @texts, $file unless grep { $_ eq $file } @texts;
        }
        print "  License: $c->{license}", (@texts ? ' (' . join(', ', map { "LICENSES/$_" } @texts) . ')' : ''), "\n";
        print "  $_\n" for @{ $c->{copyright} };
        print "  Notice: $c->{notice}\n" if defined $c->{notice};
        print "  Notices of the component: $c->{noticeFile}\n" if defined $c->{noticeFile};
    }
}
die "licenses.json: only $count components for Linux\n" if $count < 25;
