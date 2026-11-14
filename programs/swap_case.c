// Example processing program: copy stdin to stdout, swapping uppercase and
// lowercase letters. ASCII only, not valid for UTF-8. Supplied by the course.
#include <sys/types.h>
#include <stdio.h>
#include <ctype.h>

int main(int  argc, char **argv) {
	char car;

	while ((car = fgetc(stdin))!=EOF) {
		if (islower(car)) car=toupper(car);
		else if (isupper(car)) car=tolower(car);
		fputc(car, stdout);
	}
	return(0);
}
