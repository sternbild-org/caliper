// Each CI invocation must exercise a browser case. Playwright normally accepts
// a project in which every selected case skips for a missing fixture.
export default class CheckResults {
  onBegin(_config, suite) {
    this.suite = suite;
  }

  onEnd(result) {
    if (result.status === 'passed' && !this.suite.allTests().some(test => test.outcome() === 'expected')) {
      console.error('No Playwright case ran successfully.');
      return { status: 'failed' };
    }
  }
}
