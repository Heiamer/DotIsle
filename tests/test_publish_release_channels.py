import importlib.util
from pathlib import Path
import unittest
from unittest import mock

spec=importlib.util.spec_from_file_location('publish_release_channels',Path(__file__).resolve().parents[1]/'build/publish_release_channels.py')
module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)

TAG='v5.5.5'
TAG_OBJECT='1'*40
COMMIT='2'*40
OTHER='3'*40


def ls_remote(*entries):
    return ''.join('%s\t%s\n' % (sha,ref) for sha,ref in entries)


class ParseRemoteTagOutputTests(unittest.TestCase):
    def test_prefers_peeled_commit_for_annotated_tag(self):
        output=ls_remote((TAG_OBJECT,'refs/tags/v5.5.5'),(COMMIT,'refs/tags/v5.5.5^{}'))
        self.assertEqual(module.parse_remote_tag_output(output,TAG),COMMIT)

    def test_uses_plain_commit_for_lightweight_tag(self):
        self.assertEqual(module.parse_remote_tag_output(ls_remote((COMMIT,'refs/tags/v5.5.5')),TAG),COMMIT)

    def test_missing_tag_returns_empty(self):
        self.assertEqual(module.parse_remote_tag_output('',TAG),'')


class EnsureTagTests(unittest.TestCase):
    def ensure(self,remote_output,local_output):
        results=[
            mock.Mock(returncode=0,stdout=remote_output,stderr=''),
            mock.Mock(returncode=0,stdout=local_output,stderr=''),
        ]
        source={'host':'gitcode.com','owner':'Heiamer','repo':'Dotisle'}
        with mock.patch.object(module.subprocess,'run',side_effect=results) as run:
            module.ensure_tag('gitcode',source,TAG,'token',Path('.'))
        return [entry.args[0] for entry in run.call_args_list]

    def test_annotated_remote_and_lightweight_local_match(self):
        output=ls_remote((TAG_OBJECT,'refs/tags/v5.5.5'),(COMMIT,'refs/tags/v5.5.5^{}'))
        commands=self.ensure(output,COMMIT+'\n')
        self.assertEqual(commands[0][-2:],['refs/tags/v5.5.5','refs/tags/v5.5.5^{}'])
        self.assertEqual(commands[1],['git','rev-parse','v5.5.5^{}'])

    def test_lightweight_remote_and_annotated_local_match(self):
        commands=self.ensure(ls_remote((COMMIT,'refs/tags/v5.5.5')),COMMIT+'\n')
        self.assertEqual(commands[1],['git','rev-parse','v5.5.5^{}'])

    def test_mismatched_commits_still_fail(self):
        with self.assertRaises(ValueError):
            self.ensure(ls_remote((COMMIT,'refs/tags/v5.5.5')),OTHER+'\n')


if __name__=='__main__':unittest.main()
