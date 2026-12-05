#include "SecurityCheck.h"

#include "UntrustedInput.h"

#include <iostream>

using namespace RTE;

bool SecurityCheck::s_Requested = false;

bool SecurityCheck::Run() {
	// Every check runs, so that all failing cases are printed.
	bool untrustedInputPassed = UntrustedInput::Check();
	bool allPassed = untrustedInputPassed;
	if (allPassed) {
		std::cerr << "Security check passed." << std::endl;
	}
	return allPassed;
}
