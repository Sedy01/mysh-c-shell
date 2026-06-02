# mysh - A Simple C Shell

'mysh' is a small Unix-style shell written in C. I built it as a systems programming project to understand what a shell actually does behind the scenes.

The shell can read user input, parse commands, run built-in commands, start external programs, handle pipes, run background jobs, and manage simple shell variables. It also includes basic socket features for server/client communication.

## Features

* Custom shell prompt
* Built-in commands:

  * 'echo'
  * 'cd'
  * 'pwd'
  * 'cat'
  * 'wc'
  * 'ls'
  * 'kill'
  * 'ps'
* External command execution
* Piping with '|'
* Background jobs with '&'
* Basic variable assignment and expansion
* Signal handling for shell input and child processes
* Simple server/client socket functionality

## Why I Built This

I made this project to get better at C and operating systems concepts. A shell looks simple when you use it, but it connects a lot of lower-level ideas together.

This project helped me practice:

* creating processes with 'fork'
* running programs with 'exec'
* waiting for child processes
* using pipes and file descriptors
* handling signals
* managing memory manually
* parsing command input
* working with basic sockets
* debugging a shell

## How to Build

From the project root, go into the source folder:

```
cd src
```

Then build the project:

```
make
```

This should create the 'mysh' executable.

## How to Run

After building, run:

```
./mysh
```

You should see the shell prompt:

```
mysh$
```

## Example Commands

Some basic commands:

```
pwd
echo hello
ls
cat file.txt
wc file.txt
```

Example with a pipe:

```
cat file.txt | wc
```

Example background job:

```
sleep 5 &
```

## Cleaning Up

To remove compiled files:

```
make clean
```

## Notes

This project is not meant to replace a real shell like Bash or Zsh. The goal was to build a working shell from scratch and learn the systems programming ideas behind it.

The most interesting parts for me were process creation, pipes, background jobs, variables, and socket communication.

This project is still a work in progress and I plan on adding more features/fixing any known bugs.o

