package com.acl.regression_tests;

import android.app.Activity;
import android.content.res.AssetManager;
import android.widget.TextView;
import android.os.Bundle;

public class MainActivity extends Activity {
	static {
		System.loadLibrary("acl_regression_tester_android");
	}

	@Override
	public void onCreate(Bundle savedInstanceState) {
		super.onCreate(savedInstanceState);

		TextView resultTextView = new TextView(this);

		// Optional intent extra: the number of threads that run the regression tests (default: one for each core)
		// For example: adb shell am start -n "com.acl.regression_tests/com.acl.regression_tests.MainActivity" --ei num_threads 1
		int numThreads = getIntent().getIntExtra("num_threads", 0);

		int result = nativeMain(getAssets(), numThreads);

		if (result == 0)
			resultTextView.setText("Success!");
		else if (result > 0)
			resultTextView.setText("Some regression tests failed: " + result);
		else
			resultTextView.setText("Failed with error: " + result);

		setContentView(resultTextView);
	}

	public native int nativeMain(AssetManager assetManager, int numThreads);
}
